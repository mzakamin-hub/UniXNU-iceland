/*
 * The OnePlus Pad 4's ("iceland") DSI command path: kit 25d1, one DCS read from the panel (CSOT XN251 / NT36536), the
 * prerequisite of a screen off / on kit (25d2: display-off 0x28 + sleep-in 0x10, then sleep-out 0x11 + display-on 0x29).
 *
 * What is there (26a, icedsi=1, reads): both DSI hosts (DT dsi@9ac0000, dsi@9ac3000, "qcom,kaanapali-dsi-ctrl", 6G
 * v2.10, version 0x200a0000) in video mode, CTRL 0x1f7 (enable, video and command mode, 4 lanes, clock), TRIG_CTRL
 * 0x80000004 (DMA trigger by software), lanes 0x1f1f / 0x1f00: the boot chain left the panel streaming the boot
 * framebuffer in video mode, the two links bonded and synchronized (DT qcom,dual-dsi-mode, qcom,sync-dual-dsi).
 *
 * How Linux sends a command in video mode (drivers/gpu/drm/msm/dsi/dsi_host.c, registers dsi.xml, all 4 bytes up on
 * 6G, DSI_6G_REG_SHIFT): the packet goes into memory in the controller's own format (dsi_cmd_dma_add: param 0, param 1,
 * data type | virtual channel << 6, then 0x80 last | 0x40 long | 0x20 a read: a bus turn-around follows), DMA_BASE /
 * DMA_LEN name it, TRIG_DMA = 1 sends it in the next blanking (TRIG_CTRL BLOCK_DMA_WITHIN_FRAME holds it out of the
 * active lines), INTR_CTRL bit 0 (CMD_DMA_DONE) says it went; a read is preceded by SET_MAXIMUM_RETURN_PACKET_SIZE
 * (0x37) and RDBK_DATA_CTRL's clear, and the answer is in RDBK_DATA0..3 (big-endian bytes: data type 0x21 = DCS short
 * read response, 1 byte).
 *
 * Where the packet can be: the display's reads go through the apps SMMU's display bank, which the boot chain leaves
 * untranslating; the hypervisor lets the display reach the continuous-splash region alone (DT splash_region 0xfc800000,
 * 0x2b00000; dada's finding, hakios_dada_dpu.c). The boot framebuffer takes its first 32.56 MB (3392 x 2400 x 4); its
 * last 4 KB page (0xff2ff000) is outside what anyone draws or scans out: the packet goes there. Only without icescan
 * (which turns that bank's translation on with the framebuffer alone mapped): refused otherwise.
 *
 * Boot-args (none: nothing): icedcs=1 (25d1 dry): the registers as found, the buffer page as found, nothing written.
 * icedcs=2 (25d1, class C: DSI host registers only, the panel is only read): at icedcs_at s (default 60), on dsi0 alone
 * (the master link; its partner keeps streaming): TRIG_CTRL += BLOCK_DMA_WITHIN_FRAME, CMD_DMA_CTRL = FROM_FRAME_BUFFER |
 * LOW_POWER (Linux's setting), the two packets, then CMD_DMA_CTRL and TRIG_CTRL put back as found; INTR_CTRL's enables
 * are never changed (only its DMA-done status cleared, as Linux's handler does). Each step waits for DMA-done at most 100
 * ms; a timeout stops the kit (registers put back). Lines "icedcs: ..."; the answer "icedcs: 25d1 get_power_mode 0x0a ->
 * 0x.." (expected 0x9c: booster, sleep out, normal mode, display on) or the acknowledge-error word.
 *
 * icedcs=3 (25d2, after 25d1's PASS: get_power_mode 0x9c, DMA done in 74 / 77 us): the screen off and on again through
 * the same path, on both links (DT dsi@9ac3000 at +0x3000, inside dsi0's 16 KB mapping; the bonded panel takes its
 * commands on both, as Linux's dual-link Novatek panels send them), each link set up and put back as in 25d1:
 *   get_power_mode (dsi0) -> display-off 0x28 (both), 20 ms, sleep-in 0x10 (both), 120 ms -> get_power_mode (dsi0;
 *   expected 0x08: booster on only, i.e. bits sleep-out / display-on clear) -> icedcs_off ms dark (default 1000, at
 *   most 3000) -> sleep-out 0x11 (both), 120 ms, display-on 0x29 (both), 20 ms -> get_power_mode (dsi0; 0x9c again).
 * DCS short writes without a parameter (data type 0x05), low-power mode, sent in the blanking. The screen-on half is
 * always sent once the screen-off half began, also after a failed step. A link not in the state 25d1 found (enabled,
 * command mode allowed, software DMA trigger) refuses the whole kit before anything is sent. INTR_CTRL: only the
 * DMA-done status is cleared now (25d1 also cleared VIDEO_DONE, bit 16, by writing back what it read).
 * Lines "icedcs: 25d2 ..."; the verdict "icedcs: 25d2 PASS|FAIL: before 0x.., off 0x.., after 0x.., N of 8 writes done".
 * 25d2 PASSED (1 Nov 11:40: before 0x9c, off 0x08, after 0x9c, 8 of 8, both links put back, frames went on).
 *
 * 25hot1 (boot-arg fb_panelpower=1, MiniIOMobileFramebuffer selector 12 = backboardd's display power request, the
 * power button / auto-lock; after IOS-26-Hot's 0079-sweet-display-power, which only blanks the picture): the panel
 * really off and on with 25d2's commands - hakios_iceland_dsi_panel(0): display-off 0x28 (both links), 20 ms,
 * sleep-in 0x10 (both), 120 ms, get_power_mode; (1): sleep-out 0x11 (both), 120 ms, display-on 0x29 (both), 20 ms,
 * get_power_mode. Each call sets both links up as 25d2 and puts them back; a request for the state the panel is
 * already in sends nothing; refused with icescan (as 25d1). Lines "icedcs: 25hot1 panel off|on: ...".
 * icelock_at=S (25hot1's test; 0 = off): S s after start a press of the power (lock) key is posted as the key would
 * (redwood_touch_post: down, 150 ms, up), and icelock_wake (default 20) s later a second one: backboardd locks and asks
 * the display off, then wakes it. Lines "icedcs: 25hot1 lock key ...".
 */
/*
 * macOS: the kernel is prelinked into Apple's collection, whose __TEXT had no room for this iPadOS-only driver (M2). Since
 * w3-power the panel off / on of 25hot1 (hakios_iceland_dsi_panel, with send / power_mode / both) is built for macOS too, for
 * the display's power requests (iokit/Native/GopFramebuffer/NativeLegacyDisplay.cpp, disp-sleep=2); the kits 25d1 / 25d2 and
 * the lock-key test stay iPadOS-only (the __TEXT check of the build still has 300 KB of the collection's hole left).
 */
#include <sys/param.h>
#include <sys/systm.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include <machine/machine_routines.h>
#include <mach/vm_param.h>
#include <vm/memory_types.h>
#include <kern/locks.h>
#include <sys/redwood_input.h>

extern vm_offset_t ml_io_map_unmappable(vm_offset_t, vm_size_t, unsigned int);
extern void IOSleep(unsigned int milliseconds);

#define say(...) printf("icedcs: " __VA_ARGS__)

#define DSI0_PHYS               0x09ac0000u
#define SPLASH_PHYS             0xfc800000ull
#define SPLASH_SIZE             0x2b00000ull
#define PKT_PHYS                (SPLASH_PHYS + SPLASH_SIZE - 0x1000ull)     /* 0xff2ff000 */
#define FB_BYTES                (3392ull * 2400ull * 4ull)

/* 6G: dsi.xml offsets + 4 */
#define R_CTRL                  0x004
#define R_STATUS0               0x008
#define R_FIFO_STATUS           0x00c
#define R_CMD_DMA_CTRL          0x03c
#define R_DMA_BASE              0x048
#define R_DMA_LEN               0x04c
#define R_ACK_ERR               0x068
#define R_RDBK(i)               (0x06c + 4 * (i))
#define R_TRIG_CTRL             0x084
#define R_TRIG_DMA              0x090
#define R_INTR_CTRL             0x110
#define R_CLK_STATUS            0x120
#define R_RDBK_CTRL             0x1d4

#define DMA_FROM_FB             (1u << 28)
#define DMA_LOW_POWER           (1u << 26)
#define TRIG_BLOCK_DMA          (1u << 12)
#define IRQ_DMA_DONE            (1u << 0)
#define IRQ_STATUS_BITS         0x01110101u     /* CMD_DMA_DONE, CMD_MDP_DONE, VIDEO_DONE, BTA_DONE, ERROR: write 1 clears */
#define DSI1_OFFSET             0x3000u         /* dsi@9ac3000, in dsi0's 16 KB page */

static vm_offset_t dsi, pkt, dsi0;
static const char *tag = "25d1";

static inline uint32_t
rd(uint32_t off)
{
	return *(volatile uint32_t *)(dsi + off);
}

static inline void
wr(uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(dsi + off) = v;
	__asm__ volatile ("dsb sy" ::: "memory");
}

#if !defined(XNU_TARGET_OS_OSX)
static void
show(const char *when)
{
	say("%s: ctrl %08x status0 %08x fifo %08x cmd_dma_ctrl %08x dma_base %08x len %08x ack_err %08x rdbk %08x %08x %08x "
	    "%08x trig %08x intr %08x clk_status %08x rdbk_ctrl %08x\n", when, rd(R_CTRL), rd(R_STATUS0), rd(R_FIFO_STATUS),
	    rd(R_CMD_DMA_CTRL), rd(R_DMA_BASE), rd(R_DMA_LEN), rd(R_ACK_ERR), rd(R_RDBK(0)), rd(R_RDBK(1)), rd(R_RDBK(2)),
	    rd(R_RDBK(3)), rd(R_TRIG_CTRL), rd(R_INTR_CTRL), rd(R_CLK_STATUS), rd(R_RDBK_CTRL));
}
#endif /* !XNU_TARGET_OS_OSX */

/* one packet of 4 bytes (the controller's format) sent; true when DMA-done came within 100 ms */
static bool
send(const char *what, uint8_t p0, uint8_t p1, uint8_t dt, uint8_t flags)
{
	uint64_t t0, now, ns;

	*(volatile uint32_t *)pkt = (uint32_t)p0 | (uint32_t)p1 << 8 | (uint32_t)dt << 16 | (uint32_t)flags << 24;
	*(volatile uint32_t *)(pkt + 4) = 0xffffffffu;
	__asm__ volatile ("dsb sy" ::: "memory");
	wr(R_INTR_CTRL, (rd(R_INTR_CTRL) & ~IRQ_STATUS_BITS) | IRQ_DMA_DONE);  /* (write 1: clear a stale done, only it) */
	wr(R_DMA_BASE, (uint32_t)PKT_PHYS);
	wr(R_DMA_LEN, 4);
	t0 = mach_absolute_time();
	wr(R_TRIG_DMA, 1);
	for (;;) {
		uint32_t intr = rd(R_INTR_CTRL);

		now = mach_absolute_time();
		absolutetime_to_nanoseconds(now - t0, &ns);
		if (intr & IRQ_DMA_DONE) {
			wr(R_INTR_CTRL, (intr & ~IRQ_STATUS_BITS) | IRQ_DMA_DONE);
			say("%s %s: %02x %02x %02x %02x sent, DMA done after %llu us (status0 %08x ack_err %08x)\n", tag, what, p0, p1,
			    dt, flags, ns / 1000, rd(R_STATUS0), rd(R_ACK_ERR));
			return true;
		}
		if (ns > 100 * NSEC_PER_MSEC) {
			say("%s %s: NO DMA DONE in 100 ms (intr %08x status0 %08x fifo %08x)\n", tag, what, intr, rd(R_STATUS0),
			    rd(R_FIFO_STATUS));
			return false;
		}
		delay(50);
	}
}

/* 25d2: get_power_mode on dsi0: the value, or -1 (no DMA done / no DCS answer) */
static int
power_mode(const char *when)
{
	uint32_t r0;

	dsi = dsi0;
	if (!send("max return packet size 1", 0x01, 0x00, 0x37, 0x80)) {
		return -1;
	}
	wr(R_RDBK_CTRL, 1);
	wr(R_RDBK_CTRL, 0);
	if (!send("DCS read 0x0a", 0x0a, 0x00, 0x06, 0x80 | 0x20)) {
		return -1;
	}
	IOSleep(2);
	r0 = rd(R_RDBK(0));
	say("25d2 get_power_mode %s: rdbk0 %08x ack_err %08x\n", when, r0, rd(R_ACK_ERR));
	return (r0 >> 24) == 0x21 ? (int)((r0 >> 16) & 0xff) : -1;
}

/* 25d2: one DCS short write without a parameter on both links; how many went */
static unsigned
both(const char *what, uint8_t cmd)
{
	unsigned done = 0;

	for (unsigned l = 0; l < 2; l++) {
		dsi = dsi0 + l * DSI1_OFFSET;
		done += send(what, cmd, 0x00, 0x05, 0x80) ? 1 : 0;
	}
	dsi = dsi0;
	return done;
}

#if !defined(XNU_TARGET_OS_OSX)
static void
screen_off_on(void)
{
	uint32_t off_ms = 1000;
	unsigned done = 0;
	int before, during, after;

	(void)PE_parse_boot_argn("icedcs_off", &off_ms, sizeof(off_ms));
	off_ms = off_ms < 100 ? 100 : off_ms > 3000 ? 3000 : off_ms;
	before = power_mode("before");
	if (before < 0) {
		say("25d2 FAIL: no get_power_mode answer before: nothing sent\n");
		return;
	}
	done += both("display off 0x28", 0x28);
	IOSleep(20);
	done += both("sleep in 0x10", 0x10);
	IOSleep(120);
	during = power_mode("off");
	IOSleep(off_ms);
	/* the screen-on half: always, whatever went before */
	done += both("sleep out 0x11", 0x11);
	IOSleep(120);
	done += both("display on 0x29", 0x29);
	IOSleep(20);
	after = power_mode("after");
	say("25d2 %s: before %#x, off %#x%s, after %#x, %u of 8 writes done, dark %u ms (-1 / 0xffffffff: no answer)\n",
	    done == 8 && after == 0x9c ? "PASS" : "FAIL", (unsigned)before, (unsigned)during,
	    during >= 0 && (during & 0x14) == 0 ? " (sleep in, display off: seen)" : " (off state not seen)", (unsigned)after,
	    done, off_ms);
}

static void
icedcs_thread(void *arg, wait_result_t w __unused)
{
	uint32_t mode = (uint32_t)(uintptr_t)arg, at = 60, scan = 0;

	(void)PE_parse_boot_argn("icedcs_at", &at, sizeof(at));
	at = at < 20 ? 20 : at > 280 ? 280 : at;
	IOSleep(at * 1000);
	dsi = ml_io_map_unmappable(DSI0_PHYS, PAGE_SIZE, VM_WIMG_IO);
	pkt = ml_io_map_unmappable((vm_offset_t)PKT_PHYS, PAGE_SIZE, VM_WIMG_IO);
	if (dsi == 0 || pkt == 0) {
		say("25d1: no mapping (dsi %lx, page %lx)\n", (unsigned long)dsi, (unsigned long)pkt);
		return;
	}
	dsi0 = dsi;
	if (mode >= 3) {
		tag = "25d2";
	}
	{
		uint32_t nonzero = 0;

		for (uint32_t i = 0; i < PAGE_SIZE / 4; i++) {
			nonzero += *(volatile uint32_t *)(pkt + 4 * i) != 0;
		}
		say("25d1: packet page %#llx (splash region's last; the framebuffer ends at %#llx): %u of %u words not 0, first "
		    "%08x %08x\n", PKT_PHYS, SPLASH_PHYS + FB_BYTES, nonzero, (uint32_t)(PAGE_SIZE / 4), *(volatile uint32_t *)pkt,
		    *(volatile uint32_t *)(pkt + 4));
	}
	show("as found");
	if (mode < 2) {
		say("25d1 dry (icedcs=1): nothing written\n");
		return;
	}
	if (PE_parse_boot_argn("icescan", &scan, sizeof(scan)) && scan != 0) {
		say("25d1 REFUSED: icescan=%u turns the display bank's translation on (the packet page is not mapped there)\n", scan);
		return;
	}
	if (mode >= 3) {
		uint32_t c[2], d[2], t[2];

		for (unsigned l = 0; l < 2; l++) {
			dsi = dsi0 + l * DSI1_OFFSET;
			c[l] = rd(R_CTRL);
			d[l] = rd(R_CMD_DMA_CTRL);
			t[l] = rd(R_TRIG_CTRL);
			if (l == 1) {
				show("dsi1 as found");
			}
			if ((c[l] & 0x5) != 0x5 || (t[l] & 0x7) != 4) {
				say("25d2 REFUSED: dsi%u ctrl %08x (enable + command mode wanted) trig %08x (software DMA trigger wanted)\n",
				    l, c[l], t[l]);
				dsi = dsi0;
				return;
			}
		}
		for (unsigned l = 0; l < 2; l++) {
			dsi = dsi0 + l * DSI1_OFFSET;
			wr(R_TRIG_CTRL, t[l] | TRIG_BLOCK_DMA);
			wr(R_CMD_DMA_CTRL, DMA_FROM_FB | DMA_LOW_POWER);
		}
		dsi = dsi0;
		screen_off_on();
		for (unsigned l = 0; l < 2; l++) {
			dsi = dsi0 + l * DSI1_OFFSET;
			wr(R_CMD_DMA_CTRL, d[l]);
			wr(R_TRIG_CTRL, t[l]);
			show(l == 0 ? "dsi0 after (put back)" : "dsi1 after (put back)");
		}
		dsi = dsi0;
		return;
	}
	uint32_t ctrl = rd(R_CTRL), dma_ctrl = rd(R_CMD_DMA_CTRL), trig = rd(R_TRIG_CTRL);

	if ((ctrl & 0x5) != 0x5 || (trig & 0x7) != 4) {
		say("25d1 REFUSED: ctrl %08x (enable + command mode wanted) trig %08x (software DMA trigger wanted)\n", ctrl, trig);
		return;
	}
	wr(R_TRIG_CTRL, trig | TRIG_BLOCK_DMA);
	wr(R_CMD_DMA_CTRL, DMA_FROM_FB | DMA_LOW_POWER);
	/* SET_MAXIMUM_RETURN_PACKET_SIZE 1; then the read buffer cleared; then DCS read 0x0a (get_power_mode) with a turn-around */
	if (send("max return packet size 1", 0x01, 0x00, 0x37, 0x80)) {
		wr(R_RDBK_CTRL, 1);
		wr(R_RDBK_CTRL, 0);
		if (send("DCS read 0x0a", 0x0a, 0x00, 0x06, 0x80 | 0x20)) {
			IOSleep(2);
			uint32_t r0 = rd(R_RDBK(0)), ack = rd(R_ACK_ERR), cnt = (rd(R_RDBK_CTRL) >> 16) & 0xff;
			/* RDBK_DATA0 big-endian: byte 0 the response's data type, byte 1 its first value */
			uint8_t type = (uint8_t)(r0 >> 24), value = (uint8_t)(r0 >> 16);

			say("25d1 get_power_mode 0x0a -> rdbk0 %08x (type %#x value %#x), count %u, ack_err %08x: %s\n", r0, type,
			    value, cnt, ack, type == 0x21 ? (value == 0x9c ? "PASS (0x9c: booster, sleep out, normal, display on)" :
			    "PASS (an answer)") : type == 0x02 ? "the panel answered an acknowledge-error report" : "no DCS answer");
		}
	}
	wr(R_CMD_DMA_CTRL, dma_ctrl);
	wr(R_TRIG_CTRL, trig);
	show("after (put back)");
}

#endif /* !XNU_TARGET_OS_OSX: the kits */

/* ---- 25hot1: the panel off / on for the display's power requests ---- */
static LCK_GRP_DECLARE(icedcs_grp, "icedcs");
static LCK_MTX_DECLARE(icedcs_panel_lock, &icedcs_grp);
static int panel_is_on = 1;     /* (the boot chain left it on) */

int hakios_iceland_dsi_panel(int on);

int
hakios_iceland_dsi_panel(int on)
{
	uint32_t scan = 0, c[2], d[2], t[2];
	unsigned done = 0;
	int mode = -1;

	tag = "25hot1";
	if (PE_parse_boot_argn("icescan", &scan, sizeof(scan)) && scan != 0) {
		say("25hot1 panel %s: REFUSED with icescan=%u (the packet page is not mapped in the display's bank)\n",
		    on ? "on" : "off", scan);
		return -1;
	}
	lck_mtx_lock(&icedcs_panel_lock);
	if ((on != 0) == (panel_is_on != 0)) {
		lck_mtx_unlock(&icedcs_panel_lock);
		say("25hot1 panel %s: already %s, nothing sent\n", on ? "on" : "off", on ? "on" : "off");
		return 0;
	}
	if (dsi0 == 0) {
		dsi0 = ml_io_map_unmappable(DSI0_PHYS, PAGE_SIZE, VM_WIMG_IO);
	}
	if (pkt == 0) {
		pkt = ml_io_map_unmappable((vm_offset_t)PKT_PHYS, PAGE_SIZE, VM_WIMG_IO);
	}
	if (dsi0 == 0 || pkt == 0) {
		lck_mtx_unlock(&icedcs_panel_lock);
		say("25hot1 panel %s: no mapping\n", on ? "on" : "off");
		return -1;
	}
	for (unsigned l = 0; l < 2; l++) {
		dsi = dsi0 + l * DSI1_OFFSET;
		c[l] = rd(R_CTRL);
		d[l] = rd(R_CMD_DMA_CTRL);
		t[l] = rd(R_TRIG_CTRL);
		if ((c[l] & 0x5) != 0x5 || (t[l] & 0x7) != 4) {
			dsi = dsi0;
			lck_mtx_unlock(&icedcs_panel_lock);
			say("25hot1 panel %s: REFUSED: dsi%u ctrl %08x trig %08x\n", on ? "on" : "off", l, c[l], t[l]);
			return -1;
		}
	}
	for (unsigned l = 0; l < 2; l++) {
		dsi = dsi0 + l * DSI1_OFFSET;
		wr(R_TRIG_CTRL, t[l] | TRIG_BLOCK_DMA);
		wr(R_CMD_DMA_CTRL, DMA_FROM_FB | DMA_LOW_POWER);
	}
	dsi = dsi0;
	if (!on) {
		done += both("display off 0x28", 0x28);
		IOSleep(20);
		done += both("sleep in 0x10", 0x10);
		IOSleep(120);
	} else {
		done += both("sleep out 0x11", 0x11);
		IOSleep(120);
		done += both("display on 0x29", 0x29);
		IOSleep(20);
	}
	mode = power_mode(on ? "on" : "off");
	for (unsigned l = 0; l < 2; l++) {
		dsi = dsi0 + l * DSI1_OFFSET;
		wr(R_CMD_DMA_CTRL, d[l]);
		wr(R_TRIG_CTRL, t[l]);
	}
	dsi = dsi0;
	panel_is_on = on;
	lck_mtx_unlock(&icedcs_panel_lock);
	say("25hot1 panel %s: %u of 4 writes done, power mode %#x: %s\n", on ? "on" : "off", done, (unsigned)mode,
	    done == 4 && (on ? mode == 0x9c : (mode >= 0 && (mode & 0x14) == 0)) ? "PASS" : "FAIL");
	return done == 4 ? 0 : -1;
}

#if !defined(XNU_TARGET_OS_OSX)
static void
icelock_press(const char *why)
{
	say("25hot1 lock key: pressed (%s)\n", why);
	redwood_touch_post(REDWOOD_BUTTON_DOWN, REDWOOD_BUTTON_LOCK, 0, 0);
	IOSleep(150);
	redwood_touch_post(REDWOOD_BUTTON_UP, REDWOOD_BUTTON_LOCK, 0, 0);
}

static void
icelock_thread(void *arg, wait_result_t w __unused)
{
	uint32_t at = (uint32_t)(uintptr_t)arg, wake = 20;

	(void)PE_parse_boot_argn("icelock_wake", &wake, sizeof(wake));
	wake = wake < 5 ? 5 : wake > 120 ? 120 : wake;
	IOSleep(at * 1000);
	icelock_press("lock: the display should go off");
	IOSleep(wake * 1000);
	icelock_press("wake: the display should come on");
	IOSleep(5000);
	say("25hot1 lock key: done; the panel is %s\n", panel_is_on ? "on" : "off");
}

void hakios_iceland_dsi_init(void);

void
hakios_iceland_dsi_init(void)
{
	uint32_t mode = 0, lock_at = 0;
	thread_t thread;

	if (PE_parse_boot_argn("icelock_at", &lock_at, sizeof(lock_at)) && lock_at != 0) {
		lock_at = lock_at < 30 ? 30 : lock_at > 290 ? 290 : lock_at;
		if (kernel_thread_start(icelock_thread, (void *)(uintptr_t)lock_at, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		}
	}

	if (!PE_parse_boot_argn("icedcs", &mode, sizeof(mode)) || mode == 0) {
		return;
	}
	if (kernel_thread_start(icedcs_thread, (void *)(uintptr_t)mode, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
#endif /* !defined(XNU_TARGET_OS_OSX) */
