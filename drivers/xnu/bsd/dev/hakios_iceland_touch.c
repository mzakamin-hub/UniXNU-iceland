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
 * icetouch_poll_us; besides, it reads the report every 25 ms while a finger is down and every 200 ms otherwise.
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
 *   icetouch_delay=S  seconds before the first look (default 4)
 *   icetouch_poll_us=N how often the interrupt latch is looked at (default 2000)
 *   icetouch_int=0     no interrupt latch (no write to gpio158's interrupt configuration): reports read on time only
 *   icetouch_irq=1     (BTT1, default 0) the latch by the pin's interrupt: gpio158 through IRQA's TLMM dispatcher, the
 *                      thread asleep until a frame-ready edge (see "BTT1" below); icetouch_irq_ms=N the idle backstop
 *                      (default 1000, 100..10000)
 *   icetouch_half_ns=N a wait of N ns in each half clock period (default 0: the pin writes' own pace)
 *   icetouch_pen=1     the pen too, posted as finger 9 while its tip is down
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
 *                      on a line turns the whole thing off.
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
#include <sys/systm.h>

#define say(...) printf("icetouch: " __VA_ARGS__)

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern const uint8_t *redwood_image_file(const char *dir, const char *name, uint64_t *size, int *disk_out);

/*
 * BTT1 (01 Dec), icetouch_irq=1 (default 0: the latch poll exactly as before): the latch by the pin's interrupt (IRQ-PLAN P8).
 * The thread looked at gpio158's edge latch every icetouch_poll_us (2 ms), every 100 ms while the chip was asked into doze,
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
 * (the old read cadence: nothing is read later than before while touching), icetouch_irq_ms idle (the long backstop: the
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
/* kit2 g-hw (U1, iceidle_panel=<min>): a touch is input for the idle timer; one that lit the idle-dark panel is dropped */
extern int hakios_iceland_backlight_input(void);       /* bsd/dev/hakios_iceland_backlight.c */
static bool idle_swallow;
#define TOUCH_SINK              (dig_on ? "the HID digitizer (pointer off)" : "the HID pointer")
#else
#define TOUCH_SINK              "/dev/redwood-touch"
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

static uint32_t half_ticks;             /* icetouch_half_ns in timebase ticks, rounded up */

static inline void
half_wait(void)
{
	if (half_ticks) {
		uint64_t until = mach_absolute_time() + half_ticks;

		while (mach_absolute_time() < until) {
		}
	}
}

static void
spi_select(bool on)
{
	if (on) {
		pin_set(PIN_CS, false);
		(void)rd(PIN_IO(PIN_CS));
		half_wait();
	} else {
		half_wait();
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
		half_wait();
		pin_set(PIN_CLK, true);
		(void)rd(PIN_IO(PIN_CLK));
		half_wait();
		if (want) {
			in = (uint8_t)(in << 1 | pin_get(PIN_MISO));
		}
		pin_set(PIN_CLK, false);
		(void)rd(PIN_IO(PIN_CLK));
	}
	return in;
}

/* ---- the chip's SPI protocol (nt36xxx.c) ----------------------------------------------------------------------- */

/*
 * CTP_SPI_WRITE: buf[0] | 0x80, then buf[1..len-1]. CTP_SPI_READ: buf[0] & 0x7f, a dummy byte, and len - 1 bytes
 * into buf[1..] (Linux's transfer is len + 1 bytes, the data from rbuf[2]).
 */
static void
ctp_write(const uint8_t *buf, uint32_t len)
{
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
	spi_select(true);
	spi_byte(buf[0] & 0x7f, false);
	spi_byte(0, false);
	for (uint32_t i = 1; i < len; i++) {
		buf[i] = spi_byte(0, true);
	}
	spi_select(false);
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
		spi_select(true);
		spi_byte((sram & 0x7f) | 0x80, false);
		for (uint32_t i = 0; i < len; i++) {
			spi_byte(bin + i < fw_size ? fw[bin + i] : 0, false);
		}
		spi_select(false);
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

static uint32_t rotate, flip, pen_on, trace = 4;
static bool down[TOUCH_MAX_FINGER_NUM + 1];
static uint32_t last_x[TOUCH_MAX_FINGER_NUM + 1], last_y[TOUCH_MAX_FINGER_NUM + 1];
static struct {
	unsigned reads, reports, edges, handshakes, wdt, recoveries, bad, posted, downs, ups, pointer, frames;
	unsigned rebases;              /* icetouch_rebase: idle baseline looks (w8-gains) */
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

static void
post(unsigned slot, bool touching, uint32_t lx, uint32_t ly)
{
	if (touching) {
		uint32_t x, y;

		to_display(lx, ly, &x, &y);
		/* every touch-down (up to 400), and the first 12 events of any kind */
		if ((!down[slot] && seen.downs++ < 400) || seen.posted < 12) {
			say("%s %u %s at %u, %u (chip %u, %u)\n", slot == 9 && pen_on ? "pen" : "finger", slot,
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
#define READ_LEN_PEN            80                              /* ... and the pen: point_data[66..78] */
static unsigned wdt_count;
/* 20u: when a finger was last down on the screen (read by hakios_iceland_cpu.c / hakios_iceland_gpu.c for the touch floors) */
volatile uint64_t hakios_ui_touch_at;

/* nvt_ts_work_func, one report; false when it asks for the firmware to be downloaded again */
static bool
read_report(void)
{
	uint8_t p[READ_LEN_PEN];
	bool pressed[TOUCH_MAX_FINGER_NUM] = { false };
	uint32_t len = pen_on ? READ_LEN_PEN : READ_LEN_FINGERS;
	unsigned fd = 0, hs = 0;

	bzero(p, sizeof(p));
	p[0] = 0x00;
	ctp_read(p, len);
	seen.reads++;
	for (int i = 1; i < 7; i++) {
		fd += p[i] == 0xfd || p[i] == 0xfe;
		hs += p[i] == 0x77;
	}
	/* ESD protection by the firmware's watchdog: 0xfd / 0xfe for more than ten reports in a row */
	if (fd == 6) {
		if (++wdt_count > 10) {
			wdt_count = 0;
			seen.wdt++;
			say("the firmware has reset (%02x): history, then a new download\n", p[1]);
			if (p[1] == 0xfe) {
				nvt_write_addr(SWRST_SIF_ADDR, 0xaa);   /* nvt_sw_reset_idle */
				sleep_ms(15);
			}
			read_history();
			release_all();
			return false;
		}
	} else {
		wdt_count = 0;
	}
	if (hs == 6) {
		seen.handshakes++;              /* ESD protection by handshake: not a report */
		return true;
	}
	seen.reports++;
	if (seen.reports <= trace) {
		say("report %u: %02x | %02x %02x %02x %02x %02x %02x | %02x %02x %02x %02x %02x %02x | pen %02x %02x %02x %02x %02x\n",
		    seen.reports, p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], p[8], p[9], p[10], p[11], p[12], p[66], p[67],
		    p[68], p[69], p[70]);
	}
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
		hakios_ui_touch_at = mach_absolute_time();      /* 20u: a finger is down (the CPU / GPU touch floors) */
		{
			extern void hakios_user_active(const char *why);

			hakios_user_active("icetouch");         /* gains1 (P1): only while the display is dark, once per 2 s */
		}
		post(id - 1, true, lx, ly);
	}
	for (unsigned i = 0; i < TOUCH_MAX_FINGER_NUM; i++) {
		if (!pressed[i] && !(pen_on && i == 9)) {
			post(i, false, 0, 0);
		}
	}
	if (pen_on) {
		/* format 0x01: x 67-68, y 69-70, pressure 71-72, as Linux's pen device (no swap, no mirror) */
		if (p[66] == 0x01) {
			uint32_t px = (uint32_t)p[67] << 8 | p[68], py = (uint32_t)p[69] << 8 | p[70];
			uint32_t pressure = (uint32_t)p[71] << 8 | p[72];

			post(9, pressure != 0 && px < abs_x_max && py < abs_y_max, px, py);
		} else if (!pressed[9]) {
			post(9, false, 0, 0);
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

	pins_to_gpio();
	pins_report("pins as GPIOs");
	/* nvt_ts_probe: eng reset before anything, 10 ms after it */
	nvt_write_addr(ENG_RST_ADDR, 0x5a);
	sleep_ms(11);
	t0 = now_us();
	if (!nvt_identify()) {
		say("no NT36536 answers (the bus by hand, %llu us for the looks)\n", now_us() - t0);
		return false;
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
	uint32_t stage = (uint32_t)(uintptr_t)parameter, delay_s = 4, poll_us = 2000, use_int = 1, half_ns = 0;
	uint64_t next_status, last_read = 0, idle_since;
	unsigned downloads = 1;
	uint32_t rebase_s = 0;
	/* icetouch_doze: all state on the thread's stack, so the driver adds no __DATA */
	uint32_t doze_s = 0, doze_reqs = 0, doze_refused = 0;
	uint64_t doze_wakes = 0;
	bool doze_asked = false;
	/* BTT1 icetouch_irq: the pin's interrupt (NULL: the latch poll), the idle backstop and the counts, on the stack as well */
	iceirq_t *tirq = NULL;
	uint32_t irq_ms = 1000, irq_waits = 0, irq_edges = 0, irq_backstops = 0;

	PE_parse_boot_argn("icetouch_delay", &delay_s, sizeof(delay_s));
	PE_parse_boot_argn("icetouch_poll_us", &poll_us, sizeof(poll_us));
	PE_parse_boot_argn("icetouch_int", &use_int, sizeof(use_int));
	PE_parse_boot_argn("icetouch_half_ns", &half_ns, sizeof(half_ns));
	PE_parse_boot_argn("icetouch_pen", &pen_on, sizeof(pen_on));
	PE_parse_boot_argn("icetouch_flip", &flip, sizeof(flip));
	PE_parse_boot_argn("icetouch_trace", &trace, sizeof(trace));
	PE_parse_boot_argn("fbrotate", &rotate, sizeof(rotate));
	PE_parse_boot_argn("icetouch_rebase", &rebase_s, sizeof(rebase_s));
	if (rebase_s > 3600) {
		rebase_s = 3600;
	}
	PE_parse_boot_argn("icetouch_doze", &doze_s, sizeof(doze_s));
	if (doze_s > 3600) {
		doze_s = 3600;
	}
#if defined(XNU_TARGET_OS_OSX)
	PE_parse_boot_argn("icetouch_dig", &dig_on, sizeof(dig_on));
	dig_on = dig_on == 1;
#endif
	if (poll_us < 250 || poll_us > 100000) {
		poll_us = 2000;
	}
	half_ticks = 0;
	if (half_ns != 0 && half_ns <= 100000) {
		/* whatever a tick is (19.2 MHz: 52 ns; icetb24: 41.7 ns): the first tick count that is not shorter */
		uint64_t t = 0, back = 0;

		nanoseconds_to_absolutetime(half_ns, &t);
		absolutetime_to_nanoseconds(t, &back);
		half_ticks = (uint32_t)(back < half_ns ? t + 1 : t);
	}
	say("stage %u; first look in %u s (fbrotate %u, flip %u, pen %u, poll %u us, interrupt latch %u, half %u ns%s)\n",
	    stage, delay_s, rotate, flip, pen_on, poll_us, use_int, half_ns, rebase_s ? ", rebase at idle" : "");
	if (rebase_s) {
		say("icetouch_rebase=%u: after %u s with no finger down the chip's baseline state is read (G8, "
		    "ShengNovatekTouch a88c26d1's idle-gated idea; nothing else is written)\n", rebase_s, rebase_s);
	}
	if (doze_s) {
		say("icetouch_doze=%u: after %u s with no finger down the chip is asked back into doze (ShengNovatekTouch's "
		    "device-verified return, ~0.38 s/s of CPU to none; a refusal is only counted, and the idle read cadence "
		    "is kept so no touch is missed)\n", doze_s, doze_s);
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
	if (use_int && iceirq_wanted("icetouch_irq")) {
		/* BTT1: gpio158 is the dispatcher's from here (it writes INTR_CFG: rising edge, raw status, target 3, masked) */
		PE_parse_boot_argn("icetouch_irq_ms", &irq_ms, sizeof(irq_ms));
		irq_ms = irq_ms < 100 ? 100 : irq_ms > 10000 ? 10000 : irq_ms;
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
	if (use_int && tirq == NULL) {
		/* the edge detector latches the line's rising edges; the interrupt itself stays off (nothing to the GIC) */
		wr(PIN_INTR_CFG(PIN_INT), (found_intr_cfg & ~(INTR_ENABLE | INTR_DETECT_MASK)) | INTR_POL_HIGH |
		    INTR_DETECT_RISING | INTR_RAW_STATUS_EN);
		wr(PIN_INTR_STATUS(PIN_INT), 0);
	}
	pins_report("touch screen ready");
	say("touch screen ready: axes %u x %u, %s chip; reports to %s\n", abs_x_max, abs_y_max,
	    cascade ? "cascade" : "single", TOUCH_SINK);
	clock_interval_to_deadline(30, NSEC_PER_SEC, &next_status);
	idle_since = now_us();
	for (;;) {
		uint64_t now = now_us();
		bool any_down = false, edge = false, due;

		for (unsigned i = 0; i <= TOUCH_MAX_FINGER_NUM; i++) {
			any_down |= down[i];
		}
		if (tirq != NULL) {
			if (iceirq_tlmm_latched(tirq)) {
				iceirq_tlmm_ack(tirq);  /* BTT1: the dispatcher's latch, acknowledged before the read */
				seen.edges++;
				edge = true;
			}
		} else if (use_int && (rd(PIN_INTR_STATUS(PIN_INT)) & 1)) {
			wr(PIN_INTR_STATUS(PIN_INT), 0);
			seen.edges++;
			edge = true;
		}
		due = edge || now - last_read >= (any_down ? 25000u : 200000u);
		if (due) {
			last_read = now;
			if (!read_report()) {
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
				doze_asked = false;            /* the re-downloaded firmware starts active: the doze is asked again */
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
		 * refusal is only counted. While the chip is asked into doze and nothing touches, the latch poll stretches
		 * to 100 ms: the edge latch keeps any arriving touch, and the 200-ms idle read cadence above is unchanged,
		 * so the first touch is still caught as today.
		 */
		if (doze_s != 0) {
			if (any_down) {
				idle_since = now;
				doze_asked = false;
			} else if (!doze_asked && now - idle_since >= (uint64_t)doze_s * 1000000u) {
				doze_asked = true;
				doze_reqs++;
				if (nvt_custom_cmd(0x01, 0x02) == 0) {
					say("icetouch_doze: after %llu s idle the chip is asked back into doze (request %u)\n",
					    (now - idle_since) / 1000000u, doze_reqs);
				} else {
					doze_refused++;
					say("icetouch_doze: request %u was not taken (touch continues; the chip may not know doze)\n",
					    doze_reqs);
				}
			} else if (doze_asked) {
				doze_wakes++;
			}
		}
		if (mach_absolute_time() >= next_status) {
			clock_interval_to_deadline(30, NSEC_PER_SEC, &next_status);
			say("so far %u reads, %u reports, %u edges, %u handshakes, %u watchdog resets, %u bad positions, "
			    "%u posted, %u pointer, %u digitizer frames%s; last chip %u, %u -> display %u, %u\n", seen.reads, seen.reports,
			    seen.edges, seen.handshakes, seen.wdt, seen.bad, seen.posted, seen.pointer, seen.frames,
			    rebase_s ? ", %u rebase looks" : "", rebase_s ? seen.rebases : 0, seen.lx, seen.ly,
			    seen.dx, seen.dy);
			if (doze_s) {
				say("doze: %u requests, %u refused, %llu wakes after the last, idle %llu s\n", doze_reqs,
				    doze_refused, doze_wakes, (now - idle_since) / 1000000u);
			}
			if (tirq != NULL) {
				say("irq: %u waits, %u ended by a frame-ready edge, %u by the backstop; mode %s\n", irq_waits, irq_edges,
				    irq_backstops, iceirq_polling(tirq) ? "poll (the latch poll as before)" : "irq");
			}
		}
		if (tirq != NULL && !iceirq_polling(tirq)) {
			/*
			 * BTT1: acknowledged at the turn's start, read, now looked at again: an edge that came during the read is the
			 * next turn's at once; else the pin unmasked (enable on) and the thread asleep until the next edge or the
			 * backstop: 25 ms while a finger is down (now, after this turn's report), icetouch_irq_ms idle.
			 */
			if (!iceirq_tlmm_latched(tirq)) {
				uint32_t ms = irq_ms;

				for (unsigned i = 0; i <= TOUCH_MAX_FINGER_NUM; i++) {
					ms = down[i] ? 25 : ms;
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
			delay_for_interval(doze_asked && !any_down ? 100000u : poll_us, NSEC_PER_USEC);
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
