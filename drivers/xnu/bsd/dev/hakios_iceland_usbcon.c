/*
 * iceusb: a live USB serial console on the OnePlus Pad 4 (iceland, SM8850P "kaanapali"). Off unless asked.
 *
 * The DWC3 controller behind the USB-C port (usb@a600000) is brought up in device mode as ONE CDC-ACM function,
 * 1209:0001 (pid.codes' id "for private testing"; Linux cdc_acm and Windows usbser.sys bind it with no driver). Its
 * bulk IN carries everything the kernel's log gets (the tap of osfmk/arm64/loader_return.c: printf, kprintf, IOLog,
 * a panic's text), the log since the first line replayed first; its bulk OUT feeds a monitor ("usb", "help"), and on
 * macOS a line that starts with '!' is a keyboard command for iokit/Native/IcelandHid (icehid=1): "!K 2 4", "!C e9",
 * "!R", "!?" (IcelandHidProbe.cpp names them). Such a line is handed over and never logged; DTR going off, a bus reset
 * and a disconnect tell the keyboard to release what the commands hold.
 *
 *   iceusb=1        bring-up and console. Needs the tablet: on any CPU that is not Qualcomm's (MIDR implementer 0x51,
 *                   the tablet reads 0x512f0021) nothing is mapped or touched; a bring-up that stops removes the tap
 *   iceusb=2        read only: the power, clock and controller census lines; nothing is written
 *   the bring-up, all three parts: 1 the controller's block reset (GCC_USB30_PRIM_BCR), 2 the M31 eUSB2
 *                   PHY's reset and init, 4 power-up writes (GDSC, branch clocks, TCSR reference) where they read off
 *   iceusb_trace=N  the first N controller events after each bus reset go to the log (default 24)
 *   iceusb_tiers=1  USB1: the USB thread's wait follows the link (piano's tiers), not 1 / 4 ms forever (default 0)
 *   iceusb_irq=1    USB1: the core's event interrupt (INTID 165, through iceirq) ends the wait (default 0: polled, as below)
 * Without iceusb= (0): hakios_iceland_usbcon_init() returns at its first test; nothing is mapped, allocated or hooked,
 * and the loader log's tap stays NULL.
 *
 * Why a start from scratch, not U-Boot's gadget (iceland-u-boot, build tree 8489df99, read for facts):
 *   `fastboot continue` ends cmd/fastboot.c's loop in udc_device_put() (:131-132), a device_remove() of the DWC3
 *   peripheral: dwc3_remove() (drivers/usb/dwc3/core.c:1248-1256) ends the gadget, zeroes the event buffer registers
 *   and clears RUN_STOP; dwc3_shutdown_phy() runs the M31 PHY's power_off, which asserts GCC_QUSB2PHY_PRIM_BCR
 *   (drivers/phy/qcom/phy-qcom-m31-eusb2.c:188-196); then device_remove() switches the power domain off
 *   (drivers/core/device-remove.c:262-266): qcom_power_set() sets SW_COLLAPSE in GCC_USB30_PRIM_GDSCR
 *   (drivers/clk/qcom/clock-qcom.c:505-548). The branch clocks and TCSR's USB2 reference keep their enable bits (the
 *   kaanapali GCC and TCSR clock drivers have no disable: drivers/clk/qcom/clock-kaanapali.c:240, 295-297), the RPMh
 *   rails and the eUSB2 repeater stay as U-Boot set them (no regulator disable, no repeater exit). So at the
 *   hand-off nothing of U-Boot's gadget survives (its DMA memory is U-Boot's, its controller state lost with the GDSC):
 *   this driver powers the block up again, resets it, initialises the PHY and the core, and enumerates afresh. The
 *   census line says what it actually found.
 *
 * DMA and the SMMU, with no SMMU write: U-Boot's device tree gives usb@a600000 no iommus (arch/arm/dts/
 * kaanapali-oneplus-iceland.dts:193-215), so its qcom-hyp-smmu never connects the stream: stream 0x40 is routed as ABL's
 * fastboot left it, and U-Boot's own fastboot DMA works through it from its heap below relocaddr 0xaffda4000 (tablet,
 * runs/a3/probe), above 4 GiB. data-a-live measured the same SoC after `fastboot boot` (wsl/qcomusb/soc/Sm8850.h:14-16,
 * 50-53): stream 0x40 -> bank 3, translation off, stage 2 bypass, so DMA at physical addresses. The buffers here are the
 * kernel's own pages, physically contiguous, below 4 GiB when the kernel has such pages (else anywhere), used through
 * the kernel's cacheable view with clean+invalidate to the point of coherency around every hand-over: right whether the
 * bypass route is coherent or not (U-Boot and data-a-live do the same).
 *
 * Never touched: storage, the SMMU (written), the eUSB2 repeater, the QMP USB3/DP PHY, Type-C, the charger, interrupts
 * (the controller is polled, its event interrupt masked; iceusb_irq=1 alone unmasks it: USB1's block, before enter_host).
 *
 * Sources and licences.
 *   The structure follows UniXNU-piano package/PianoDwc3 (Copyright (c) 2026, UniXNU-piano contributors,
 *   BSD-2-Clause-Patent; read at ea12db1): the takeover order (PianoDwc3.cpp:1586-1702), the polled gadget core
 *   (Dwc3Gadget.h:115-248 soft reset / init / run / halt / poll, :399-492 commands and transfers, :494-733 EP0,
 *   :1078-1136 bulk) and the descriptors (UsbDescriptors.h:50-110), re-written in C for one ACM function behind its
 *   IAD. Kept from it: the device role before the soft reset, both PHY suspend controls off around it, DWC_usb31's
 *   20 ms reset polls and 50 ms settle, DCFG.DevAddr in SET_ADDRESS's SETUP stage, END TRANSFER with ForceRM and no
 *   completion event (then Linux's 2 ms, gadget.c:446-448), the VBUS/session override before RUN_STOP.
 *   data-a-live wsl/qcomusb (MIT): the SM8850 hand-over state and the cacheable DMA with cache maintenance (Dwc3.c).
 *   Register facts only, no text (GPL-2.0), from the owner's mainline Linux a2e1ea44d3c3: kaanapali.dtsi:4014-4027,
 *   5001-5066 (usb, M31 PHY, iommus 0x40); gcc-kaanapali.c:1309-1311, 1389-1391, 2997-3044, 3184-3194, 3414, 3419;
 *   tcsrcc-kaanapali.c:70-75 (0x1505c, kaanapali.dtsi:2951-2953 base 0x1fc0000); phy-qcom-m31-eusb2.c:21-60, 85-116,
 *   191-225; dwc3-qcom.c:32-47, 252-263, 668-685, 949-961; core.c:322-373, 710-779, 1026-1068, 1350-1417; core.h
 *   (offsets, bits); gadget.c:2956-2972 (NUMP); ep0.c:607-626 (SET_ADDRESS).
 *
 * Lines start "iceusb: " (the loader log keeps them). The track: build/runs/usbcon/MANIFEST.md.
 */
#include <kern/clock.h>
#include <kern/sched_prim.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <machine/atomic.h>
#include <vm/memory_types.h>
#include <vm/vm_kern.h>
#include <vm/vm_kern_xnu.h>
#include <pexpert/pexpert.h>
#include <sys/systm.h>
#include <stdarg.h>

extern vm_offset_t ml_io_map_unmappable(vm_offset_t phys_addr, vm_size_t size, unsigned int flags);
extern uint64_t kvtophys(vm_offset_t va);
extern kern_return_t thread_terminate(thread_t thread);
extern void loader_log_tap_install(void (*tap)(char c));       /* osfmk/arm64/loader_return.c */
extern void loader_log_line(const char *line);

void hakios_iceland_usbcon_init(void);
void hakios_iceland_usbcon_quiesce(void);
#if defined(XNU_TARGET_OS_OSX)
extern void iceland_hid_line(const char *line);                 /* iokit/Native/IcelandHid/IcelandHidProbe.cpp: both */
extern void iceland_hid_port_closed(void);                      /* return at once without icehid=1 */
#endif

/* ---- hardware facts (the sources above) -------------------------------------------------------------------- */
#define GCC_USB_PA      0x00139000ULL           /* GCC 0x100000 + 0x39000: the USB30_PRIM block */
#define G_BCR           0x000                   /* GCC_USB30_PRIM_BCR */
#define G_GDSCR         0x004                   /* usb30_prim_gdsc: bit 0 SW_COLLAPSE, bit 31 PWR_ON */
#define G_CFG_GDSCR     0x008                   /* bit 16 POWER_UP_COMPLETE (POLL_CFG_GDSCR) */
#define G_MASTER        0x018                   /* branch CBCRs: bit 0 enable, bit 1 HW_CTL, bit 31 CLK_OFF */
#define G_SLEEP         0x028
#define G_UTMI          0x02c
#define G_MASTER_RCG    0x034
#define G_UTMI_RCG      0x04c
#define G_CFG_NOC       0x090                   /* voted, hardware clock gating */
#define G_AGGRE         0x094                   /* voted, hardware clock gating */
#define GCC_QUSB2_PA    0x00112000ULL           /* GCC_QUSB2PHY_PRIM_BCR, the M31 PHY's reset */
#define TCSR_PA         0x01fd5000ULL           /* TCSR 0x1fc0000 + 0x15000 */
#define T_USB2_CLKREF   0x05c                   /* tcsr_usb2_clkref_en 0x1505c, bit 0 */
#define M31_PA          0x088e3000ULL
#define DWC_PA          0x0a60c000ULL           /* the core's global and device registers, 0xc000-0xcfff */
#define QS_PA           0x0a6f8000ULL           /* QSCRATCH at 0xf8800 */
#define SMMU_PA         0x15000000ULL
#define USB_STREAM      0x40u

/* DWC3 (core offsets) */
#define GCTL            0xc110
#define GSNPSID         0xc120
#define GHWPARAMS0      0xc140
#define GHWPARAMS1      0xc144
#define GHWPARAMS3      0xc14c
#define GHWPARAMS7      0xc15c
#define GUSB2PHYCFG     0xc200
#define GUSB3PIPECTL    0xc2c0
#define GEVNTADRLO      0xc400
#define GEVNTADRHI      0xc404
#define GEVNTSIZ        0xc408
#define GEVNTCOUNT      0xc40c
#define DCFG            0xc700
#define DCTL            0xc704
#define DEVTEN          0xc708
#define DSTS            0xc70c
#define DALEPENA        0xc720
#define DEPCMD(n)       (0xc80cu + 16u * (n))   /* PAR2, PAR1, PAR0 at -12, -8, -4 */

#define RUN_STOP        (1u << 31)
#define CSFTRST         (1u << 30)
#define DEVCTRLHLT      (1u << 22)
#define CMDACT          (1u << 10)
#define FORCERM         (1u << 11)
#define TRB_HWO         (1u << 0)
#define TRB_LST         (1u << 1)
#define TRB_CHN         (1u << 2)
#define TRB_ISP_IMI     (1u << 10)
#define TRB_IOC         (1u << 11)
enum { C_EPCFG = 1, C_XFERRES = 2, C_SETSTALL = 4, C_CLRSTALL = 5, C_START = 6, C_END = 8, C_STARTCFG = 9 };
enum { T_NORMAL = 1, T_SETUP = 2, T_STATUS2 = 3, T_STATUS3 = 4, T_DATA = 5 };
enum { E_CONTROL = 0, E_BULK = 2, E_INTR = 3 };

/* QSCRATCH (in its page) */
#define QS_GENERAL      0x808                   /* bit 0 PIPE_UTMI_CLK_SEL, 3 PIPE3_PHYSTATUS_SW, 8 PIPE_UTMI_CLK_DIS */
#define QS_HS_PHY       0x810                   /* bit 20 UTMI_OTG_VBUS_VALID, 28 SW_SESSVLD_SEL */
#define QS_SS_PHY       0x830                   /* bit 24 LANE0_PWR_PRESENT */

/* the M31 PHY's init (offset, mask, value in place): setup, FSEL 38.4 MHz, override, reset (Linux m31 :85-116, 220-225).
 * A row with mask 0 is skipped (not written): row M31_HSD is UH8's XCFGI_199_192 HS_DISCONNECT_EN_TX, made {0x1bc, 0x10,
 * 0x10} only by iceusbh 0x1000 (linux 9045ca65 m31 :110-128: after SIDDQ = 0, before POR = 0). */
#define M31_HSD 16
static uint32_t m31_seq[][3] = {
	{ 0x094, 0x02, 0x02 }, { 0x050, 0x02, 0x02 }, { 0x054, 0x01, 0x01 }, { 0x154, 0x01, 0x00 }, { 0x0b8, 0x01, 0x01 },
	{ 0x054, 0x70, 0x60 },
	{ 0x1a8, 0x80, 0x80 }, { 0x16c, 0x0c, 0x00 }, { 0x17c, 0x0f, 0x07 }, { 0x168, 0x07, 0x00 }, { 0x15c, 0x03, 0x00 },
	{ 0x064, 0x08, 0x08 }, { 0x064, 0x04, 0x04 }, { 0x03c, 0x01, 0x01 }, { 0x054, 0x02, 0x02 }, { 0x054, 0x04, 0x00 },
	{ 0x1bc, 0x00, 0x00 },
	{ 0x050, 0x02, 0x00 }, { 0x064, 0x08, 0x00 }, { 0x094, 0x02, 0x00 },
};

/* ---- the DMA region: physically contiguous, the kernel's cacheable view, clean+invalidate at every hand-over ---- */
#define DMA_BYTES       0x8000u
#define EV_OFF          0x0000u                 /* event buffer 0, 4 KiB */
#define EV_BYTES        0x1000u
#define TRB_OFF(p)      (0x1000u + 128u * (p))  /* two TRBs per physical endpoint, 128 bytes apart (cache lines) */
#define SETUP_OFF       0x1800u
#define ZERO_OFF        0x1880u
#define EP0_OFF         0x2000u
#define EP0_BYTES       0x1000u
#define OUT_OFF         0x3000u
#define OUT_BYTES       0x1000u
#define IN_OFF          0x4000u
#define IN_BYTES        0x4000u
#define NPHYS           6u                      /* EP0 out/in; 1 IN notify (3); 2 OUT (4), 2 IN (5) */
#define P_NOTIFY        3u
#define P_OUT           4u
#define P_IN            5u

#define RING_BYTES      (256u * 1024u)

enum { S_OFF, S_UP, S_RUN, S_STOP, S_FAIL };

static struct {
	uint32_t level, smmu, steps, trace;
	uint32_t state;
	bool powered;                           /* the core's GDSC and clocks read on: its registers may be touched */
	bool quiet;                             /* in loader_return(): lines to the loader log only (no printf) */
	vm_offset_t gcc, qusb, tcsr, m31, dwc, qs;
	uint8_t *dma;
	uint64_t dma_pa;
	uint32_t line;                          /* the data cache line (CTR_EL0.DminLine) */
	uint32_t ev_pos;
	uint32_t snpsid;
	/* gadget */
	uint8_t phase, data_phys, status_phys, three_stage, configured, address, high_speed, pend_addr, pend_cfg;
	uint8_t new_addr, new_cfg, out_line_coding;
	uint16_t mps;
	struct { uint8_t busy, res; uint32_t posted; } ep[NPHYS];
	uint8_t line_coding[7];
	uint16_t line_state;
	uint32_t trace_left, setups_noted, snaps;
	bool rearmed;                           /* S16-K5 C2-M04: the one soft disconnect of this boot was done */
	uint64_t ep0_since, run_at, last_snap;
	/* counters */
	uint32_t events, resets, connects, disconnects, setups, stalls, cmd_errors, stale;
	uint64_t in_bytes, out_bytes;
	/* monitor */
	char mon[64];
	uint32_t mon_len;
	uint8_t mon_cmd;
	uint32_t hid_lines;                     /* '!' lines handed to the keyboard (a count: never their text) */
} u;

static char *ring;
static uint32_t ring_head, ring_tail;   /* producer: the tap, under the loader log's lock; consumer: one at a time */
static uint64_t ring_drops, drops_told;
static uint32_t in_op;                  /* the USB thread is inside the gadget: a quiesce then only halts */

enum { PH_IDLE, PH_SETUP, PH_DATA, PH_WAIT_STATUS, PH_STATUS };

/* kit2 QUIET8 (osfmk/arm64/loader_return.c): icequiet (default 1; icequiet=0 on a line: loud) turns a family of lines off; 0x02 = the periodic statistics; 0x40 = the console */
extern uint32_t hakios_icequiet(uint32_t family);
#define ICEQUIET_STATS  0x02u
#define icequiet_stat(print, ...) do { if (!hakios_icequiet(ICEQUIET_STATS)) { print(__VA_ARGS__); } } while (0)
#define ICEQUIET_USBCON 0x40u
/* ---- the console tap and its ring ------------------------------------------------------------------------- */
static void
iceusb_tap(char c)
{
	uint32_t h = ring_head;

	if (h - os_atomic_load(&ring_tail, acquire) >= RING_BYTES) {
		ring_drops++;
		return;
	}
	ring[h & (RING_BYTES - 1)] = c;
	os_atomic_store(&ring_head, h + 1, release);
}

static uint32_t
ring_take(uint8_t *dst, uint32_t cap)
{
	uint32_t t = ring_tail, n = os_atomic_load(&ring_head, acquire) - t;

	if (n > cap) {
		n = cap;
	}
	for (uint32_t i = 0; i < n; i++) {
		dst[i] = (uint8_t)ring[(t + i) & (RING_BYTES - 1)];
	}
	os_atomic_store(&ring_tail, t + n, release);
	return n;
}

static uint32_t
ring_used(void)
{
	return os_atomic_load(&ring_head, acquire) - ring_tail;
}

/* one line: printf (the console, so the ring and the loader log too), or straight into the loader log when quiet */
static void note(const char *fmt, ...) __printflike(1, 2);
static void
note(const char *fmt, ...)
{
	char line[512];
	va_list ap;
	int n;

	va_start(ap, fmt);
	n = vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	if (n >= (int)sizeof(line)) {
		line[sizeof(line) - 2] = '\n';          /* cut, but still a line of its own */
	}
	if (u.quiet) {
		loader_log_line(line);
	} else {
		printf("%s", line);
	}
}

/* ---- MMIO, time, cache --------------------------------------------------------------------------------------- */
static inline uint32_t
rd(vm_offset_t a)
{
	uint32_t v;

	__asm__ volatile ("ldr %w0, [%1]" : "=r" (v) : "r" (a) : "memory");
	return v;
}

static inline void
wr(vm_offset_t a, uint32_t v)
{
	__asm__ volatile ("str %w0, [%1]" : : "r" (v), "r" (a) : "memory");
}

static inline void
dsb(void)
{
	__asm__ volatile ("dsb sy" : : : "memory");
}

#define GCC(o)  (u.gcc + (o))
#define DWC(o)  (u.dwc + ((o) - 0xc000u))
#define QS(o)   (u.qs + (o))
#define M31(o)  (u.m31 + (o))

static uint64_t
now_us(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000;
}

/* the USB thread may sleep (delay() blocks there); inside loader_return() (quiet) only a busy wait on the timebase */
static void
wait_us(uint32_t us)
{
	uint64_t interval, deadline;

	if (!u.quiet) {
		delay(us);
		return;
	}
	nanoseconds_to_absolutetime((uint64_t)us * NSEC_PER_USEC, &interval);
	deadline = mach_absolute_time() + interval;
	while (mach_absolute_time() < deadline) {
		__asm__ volatile ("yield" : : : "memory");
	}
}

/* until (reg & mask) == want; false at the limit */
static bool
wait_bits(vm_offset_t reg, uint32_t mask, uint32_t want, uint32_t limit_us, uint32_t step_us)
{
	for (uint32_t t = 0; t <= limit_us; t += step_us) {
		if ((rd(reg) & mask) == want) {
			return true;
		}
		wait_us(step_us);
	}
	return (rd(reg) & mask) == want;
}

/* clean and invalidate [off, off + len) of the DMA region to the point of coherency */
static void
dma_sync(uint32_t off, uint32_t len)
{
	uintptr_t a = ((uintptr_t)u.dma + off) & ~((uintptr_t)u.line - 1), end = (uintptr_t)u.dma + off + len;

	for (; a < end; a += u.line) {
		__asm__ volatile ("dc civac, %0" : : "r" (a) : "memory");
	}
	dsb();
}

static vm_offset_t
map4k(uint64_t pa)
{
	return ml_io_map_unmappable((vm_offset_t)pa, 0x1000, VM_WIMG_IO);
}

/* ---- census (read only) ---------------------------------------------------------------------------------------- */
/* the core's registers may be read: GDSC on, the block not held in reset, the master and AXI branches running */
static bool
clocks_on(void)
{
	return (rd(GCC(G_GDSCR)) & (1u << 31)) && !(rd(GCC(G_BCR)) & 1u) && !(rd(GCC(G_MASTER)) & (1u << 31)) &&
	       (!(rd(GCC(G_CFG_NOC)) & (1u << 31)) || (rd(GCC(G_CFG_NOC)) & 2u)) &&
	       (!(rd(GCC(G_AGGRE)) & (1u << 31)) || (rd(GCC(G_AGGRE)) & 2u));
}

static void
census(const char *when)
{
	note("iceusb: %s: gdscr %08x cfg %08x bcr %08x master %08x sleep %08x utmi %08x cfg_noc %08x aggre %08x "
	    "rcg %08x/%08x %08x/%08x qusb2 bcr %08x clkref %08x\n", when, rd(GCC(G_GDSCR)), rd(GCC(G_CFG_GDSCR)),
	    rd(GCC(G_BCR)), rd(GCC(G_MASTER)), rd(GCC(G_SLEEP)), rd(GCC(G_UTMI)), rd(GCC(G_CFG_NOC)), rd(GCC(G_AGGRE)),
	    rd(GCC(G_MASTER_RCG)), rd(GCC(G_MASTER_RCG + 4)), rd(GCC(G_UTMI_RCG)), rd(GCC(G_UTMI_RCG + 4)), rd(u.qusb),
	    rd(u.tcsr + T_USB2_CLKREF));
	u.powered = clocks_on();
	if (!u.powered) {
		note("iceusb: %s: the core is off, in reset or unclocked: its registers are not read\n", when);
		return;
	}
	note("iceusb: %s: core %08x gctl %08x dcfg %08x dctl %08x dsts %08x u2phy %08x u3pipe %08x ev %08x%08x/%08x/%08x "
	    "hw0 %08x hw1 %08x hw3 %08x hw7 %08x qs %08x %08x %08x\n", when, rd(DWC(GSNPSID)), rd(DWC(GCTL)), rd(DWC(DCFG)),
	    rd(DWC(DCTL)), rd(DWC(DSTS)), rd(DWC(GUSB2PHYCFG)), rd(DWC(GUSB3PIPECTL)), rd(DWC(GEVNTADRHI)),
	    rd(DWC(GEVNTADRLO)), rd(DWC(GEVNTSIZ)), rd(DWC(GEVNTCOUNT)), rd(DWC(GHWPARAMS0)), rd(DWC(GHWPARAMS1)),
	    rd(DWC(GHWPARAMS3)), rd(DWC(GHWPARAMS7)), rd(QS(QS_GENERAL)), rd(QS(QS_HS_PHY)), rd(QS(QS_SS_PHY)));
}

/* stream 0x40's route, read only: global page 0 and the bank's own page; never GR1 (CBAR/CBA2R) */
static void
smmu_census(void)
{
	vm_offset_t g = map4k(SMMU_PA), cb;
	uint32_t id0, id1, n, smr, s2cr = 0, slot = ~0u, pages, shift;

	if (g == 0) {
		return;
	}
	id0 = rd(g + 0x20);
	id1 = rd(g + 0x24);
	n = id0 & 0xff;
	for (uint32_t i = 0; i < n && i < 128; i++) {
		smr = rd(g + 0x800 + 4 * i);
		if ((smr & 0x80000000u) && ((smr ^ USB_STREAM) & 0x7fffu & ~((smr >> 16) & 0x7fffu)) == 0) {
			slot = i;
			s2cr = rd(g + 0xc00 + 4 * i);
			break;
		}
	}
	note("iceusb: smmu: id0 %08x id1 %08x cr0 %08x; stream 0x40: slot %d smr %08x s2cr %08x\n", id0, id1, rd(g),
	    (int)slot, slot != ~0u ? rd(g + 0x800 + 4 * slot) : 0, s2cr);
	if (slot == ~0u || ((s2cr >> 16) & 3) != 0) {
		return;
	}
	shift = (id1 >> 31) ? 16 : 12;
	pages = 2u << ((id1 >> 28) & 7);
	cb = map4k(SMMU_PA + ((uint64_t)(pages + (s2cr & 0xff)) << shift));
	if (cb != 0) {
		note("iceusb: smmu: bank %u sctlr %08x tcr %08x ttbr0 %08x%08x\n", s2cr & 0xff, rd(cb), rd(cb + 0x30),
		    rd(cb + 0x24), rd(cb + 0x20));
	}
}

/* ---- endpoint commands and transfers ---------------------------------------------------------------------------- */
static bool
cmd(uint32_t phys, uint32_t command, uint32_t p0, uint32_t p1, uint32_t p2, uint32_t *result)
{
	vm_offset_t c = DWC(DEPCMD(phys));
	uint32_t v = 0;

	wr(c - 12, p2);
	wr(c - 8, p1);
	wr(c - 4, p0);
	dsb();
	wr(c, command | CMDACT);
	if ((command & 0xf) == C_END) {
		/* END TRANSFER without CmdIOC: no CmdAct poll (DWC_usb31 need not clear it), 2 ms instead (gadget.c:385-392, 446-448) */
		wait_us(2000);
		return true;
	}
	for (uint32_t i = 0; i < 1000; i++) {
		v = rd(c);
		if (!(v & CMDACT)) {
			if (result != NULL) {
				*result = v;
			}
			if ((v >> 12) & 0xf) {
				u.cmd_errors++;
				note("iceusb: ep %u command %#x: status %u\n", phys, command & 0xf, (v >> 12) & 0xf);
				return false;
			}
			return true;
		}
		wait_us(10);
	}
	u.cmd_errors++;
	note("iceusb: ep %u command %#x: timeout (%08x)\n", phys, command & 0xf, v);
	return false;
}

static bool
ep_config(uint32_t phys, uint32_t type, uint32_t mps, bool modify, uint32_t interval_m1)
{
	uint32_t p0 = (type << 1) | (mps << 3) | (modify ? 2u << 30 : 0), p1 = (1u << 8) | (phys << 25);

	if ((phys & 1) && type != E_CONTROL) {
		p0 |= (phys >> 1) << 17;                /* IN endpoint n sends from TX FIFO n */
	}
	if (type == E_CONTROL) {
		p1 |= 1u << 10;                         /* XferNotReady: the control stages */
	}
	if (type == E_INTR) {
		p1 |= interval_m1 << 16;
	}
	return cmd(phys, C_EPCFG, p0, p1, 0, NULL);
}

static bool
xfer_start(uint32_t phys, uint32_t off, uint32_t len, uint32_t ctl, bool zlp)
{
	volatile uint32_t *t = (volatile uint32_t *)(void *)(u.dma + TRB_OFF(phys));
	uint64_t buf = u.dma_pa + off, zero = u.dma_pa + ZERO_OFF, trb = u.dma_pa + TRB_OFF(phys);
	uint32_t v = 0;

	t[0] = (uint32_t)buf;
	t[1] = (uint32_t)(buf >> 32);
	t[2] = len;
	if (zlp) {
		t[4] = (uint32_t)zero;
		t[5] = (uint32_t)(zero >> 32);
		t[6] = 0;
		t[7] = TRB_HWO | TRB_LST | TRB_IOC | TRB_ISP_IMI | (ctl << 4);
		t[3] = TRB_HWO | TRB_CHN | (ctl << 4);
	} else {
		t[3] = TRB_HWO | TRB_LST | TRB_IOC | TRB_ISP_IMI | (ctl << 4);
	}
	if (len != 0) {
		dma_sync(off, len);
	}
	dma_sync(TRB_OFF(phys), 32);
	u.ep[phys].busy = 1;                    /* even a refused START may have read the TRB: ours again only by END */
	u.ep[phys].posted = len;
	if (!cmd(phys, C_START, (uint32_t)(trb >> 32), (uint32_t)trb, 0, &v)) {
		cmd(phys, C_END | FORCERM, 0, 0, 0, NULL);
		u.ep[phys].busy = 0;
		return false;
	}
	u.ep[phys].res = (uint8_t)((v >> 16) & 0x7f);
	return true;
}

static void
xfer_end(uint32_t phys)
{
	if (!u.ep[phys].busy) {
		return;
	}
	/* ForceRM, no completion event: the TRB is ours again after cmd()'s wait (PianoDwc3 endXfer; gadget.c:1796-1829) */
	cmd(phys, C_END | FORCERM | ((uint32_t)u.ep[phys].res << 16), 0, 0, 0, NULL);
	u.ep[phys].busy = 0;
}

static void
arm_setup(void)
{
	u.phase = PH_SETUP;
	u.ep0_since = now_us();
	if (!xfer_start(0, SETUP_OFF, 8, T_SETUP, false)) {
		note("iceusb: SETUP not armed\n");
	}
}

static void
stall_restart(void)
{
	u.stalls++;
	xfer_end(0);
	xfer_end(1);
	cmd(0, C_SETSTALL, 0, 0, 0, NULL);      /* cleared by the core with the next SETUP */
	u.pend_addr = u.pend_cfg = 0;
	arm_setup();
}

/*
 * ---- descriptors (USB 2.0 ch. 9, the IAD ECN, CDC 1.2 / PSTN 1.2): one ACM function behind an interface association,
 * as PianoDwc3's (a composite device: Windows' usbccgp + usbser, Linux cdc_acm and macOS bind it with no driver) ----
 */
static uint8_t d_device[18] = { 18, 1, 0x00, 0x02, 0xef, 0x02, 0x01, 64, 0x09, 0x12, 0x01, 0x00, 0x00, 0x01, 1, 2, 3, 1 };
static uint8_t d_config[75] = {
	9, 2, 75, 0, 2, 1, 0, 0xc0, 50,                         /* type patched (2 or 7), self powered */
	8, 0x0b, 0, 2, 0x02, 0x02, 0x01, 0,                     /* interface association: interfaces 0-1, CDC ACM */
	9, 4, 0, 0, 1, 0x02, 0x02, 0x01, 0,                     /* communications interface, ACM, AT commands */
	5, 0x24, 0x00, 0x10, 0x01,                              /* header, CDC 1.10 */
	5, 0x24, 0x01, 0x00, 1,                                 /* call management: data interface 1 */
	4, 0x24, 0x02, 0x02,                                    /* ACM: line coding and serial state */
	5, 0x24, 0x06, 0, 1,                                    /* union */
	7, 5, 0x81, 0x03, 16, 0, 9,                             /* notification IN: interval patched */
	9, 4, 1, 0, 2, 0x0a, 0, 0, 0,                           /* data interface */
	7, 5, 0x02, 0x02, 0, 2, 0,                              /* bulk OUT: packet size patched */
	7, 5, 0x82, 0x02, 0, 2, 0,                              /* bulk IN */
};
static char s_maker[] = "iceland";
static char s_product[] = "iceland XNU console";
static char s_serial[] = "ICEUSB0";

static uint32_t
config_descriptor(uint8_t *out, uint8_t type, bool hs)
{
	memcpy(out, d_config, sizeof(d_config));
	out[1] = type;
	out[51] = hs ? 9 : 32;                          /* the notification endpoint's interval: 32 ms either way */
	out[65] = out[72] = hs ? 0x00 : 0x40;           /* the bulk pair's packet size: 512 or 64 */
	out[66] = out[73] = hs ? 0x02 : 0x00;
	return sizeof(d_config);
}

static uint32_t
string_descriptor(uint8_t *out, uint32_t index)
{
	const char *s = index == 1 ? s_maker : index == 2 ? s_product : s_serial;
	uint32_t n = 0;

	if (index == 0) {
		out[0] = 4; out[1] = 3; out[2] = 0x09; out[3] = 0x04;
		return 4;
	}
	if (index > 3) {
		return 0;
	}
	for (; s[n] != 0; n++) {
		out[2 + 2 * n] = (uint8_t)s[n];
		out[3 + 2 * n] = 0;
	}
	out[0] = (uint8_t)(2 + 2 * n);
	out[1] = 3;
	return 2 + 2 * n;
}

/* ---- the bulk side ------------------------------------------------------------------------------------------------ */
static void
unconfigure(void)
{
	for (uint32_t p = 2; p < NPHYS; p++) {
		xfer_end(p);
	}
	wr(DWC(DALEPENA), 3);
	u.configured = 0;
}

static bool
configure(void)
{
	uint32_t mps = u.high_speed ? 512 : 64;

	if (!ep_config(P_NOTIFY, E_INTR, 16, false, u.high_speed ? 8 : 0) || !ep_config(P_OUT, E_BULK, mps, false, 0) ||
	    !ep_config(P_IN, E_BULK, mps, false, 0)) {
		return false;
	}
	wr(DWC(DALEPENA), 3u | 1u << P_NOTIFY | 1u << P_OUT | 1u << P_IN);
	return true;
}

/*
 * ---- K2 D7 (wave 1129b): KDP over this console, boot-arg icekdp_usb=1 (default 0: nothing registered) ---------------
 * The framing: hakios_iceland_kdpframe.h (MEIZU-22 QcomUsbKdp.h's, MIT, written again). With the word, once the gadget
 * runs, this console registers itself as KDP's packet transport (kdp_register_send_receive: refused without a debug=
 * boot-arg or when debugging is restricted; the line says which). KDP then calls icekdp_send / icekdp_recv with every
 * other CPU stopped: they poll the controller themselves (the USB thread is frozen; a busy wait, as in the quiesce),
 * frames go out whole on bulk IN, and bulk OUT bytes go to the frame reader instead of the monitor. The reader and one
 * waiting frame live in the DMA region's IN buffer past 8 KiB (no __DATA: K2's budget), so pump() forgets them before it
 * writes there. A console line "kdp" enters the debugger (Debugger()); a panic with KDP registered waits for lldb.
 * If the USB thread was inside the gadget when the CPUs stopped, the calls are refused (counted): KDP retries, but that
 * stop cannot be debugged this way. Lines "iceusb: kdp:".
 */
#include "hakios_iceland_kdpframe.h"
extern void kdp_register_send_receive(void (*send)(void *, unsigned int), void (*receive)(void *, unsigned int *, unsigned int));
extern boolean_t kernel_debugging_restricted(void);                     /* the three: osfmk/kdp/kdp_en_debugger.h, kern/debug.h */
extern void Debugger(const char *message);
extern unsigned int debug_boot_arg;
#define KDP_RX_OFF      (IN_OFF + 0x2000u)      /* the reader: ICEKDP_HEADER_BYTES + ICEKDP_MAX_FRAME */
#define KDP_WAIT_OFF    (IN_OFF + 0x2800u)      /* one whole frame not yet taken by KDP */
static uint32_t poll_events(void);
static uint32_t ikdp_on, ikdp_wait_len, ikdp_tx, ikdp_tx_lost, ikdp_rx, ikdp_rx_bad, ikdp_refused;
static bool ikdp_inside;                 /* inside icekdp_send / icekdp_recv: OUT bytes are the reader's */
static struct icekdp_reader ikdp_reader;

static void
ikdp_byte(uint8_t c)
{
	int n = icekdp_byte(&ikdp_reader, c);

	if (n < 0) {
		ikdp_rx_bad++;
	} else if (n > 0) {
		if (ikdp_wait_len == 0) {
			memcpy(u.dma + KDP_WAIT_OFF, ikdp_reader.bytes + ICEKDP_HEADER_BYTES, (size_t)n);
			ikdp_wait_len = (uint32_t)n;
		} else {
			ikdp_rx_bad++;                   /* one frame waits already: KDP sends this one again */
		}
	}
}

static bool
ikdp_enter(bool *quiet)
{
	if (!ikdp_on || u.state != S_RUN || !u.configured || os_atomic_load(&in_op, acquire) != 0) {
		ikdp_refused++;
		return false;
	}
	os_atomic_store(&in_op, 1, release);
	*quiet = u.quiet;
	u.quiet = true;                         /* busy waits, lines to the loader log only */
	ikdp_inside = true;
	return true;
}

static void
ikdp_leave(bool quiet)
{
	ikdp_inside = false;
	u.quiet = quiet;
	os_atomic_store(&in_op, 0, release);
}

/* the events, and bulk OUT armed again (pump() does that otherwise) */
static void
ikdp_service(void)
{
	poll_events();
	if (u.configured && !u.ep[P_OUT].busy) {
		xfer_start(P_OUT, OUT_OFF, OUT_BYTES, T_NORMAL, false);
	}
}

static void
icekdp_send(void *pkt, unsigned int len)
{
	uint8_t *in = u.dma + IN_OFF;
	uint32_t n = len + ICEKDP_HEADER_BYTES, mps = u.high_speed ? 512 : 64;
	uint64_t until;
	bool quiet;

	if (pkt == NULL || len < 14 || len > ICEKDP_MAX_FRAME || !ikdp_enter(&quiet)) {
		return;
	}
	for (until = now_us() + 100000; u.configured && u.ep[P_IN].busy && now_us() < until;) {
		ikdp_service();
	}
	if (u.configured && !u.ep[P_IN].busy) {
		icekdp_header(in, (const uint8_t *)pkt, len);
		memcpy(in + ICEKDP_HEADER_BYTES, pkt, len);
		if (xfer_start(P_IN, IN_OFF, n, T_NORMAL, n % mps == 0)) {
			ikdp_tx++;
			for (until = now_us() + 100000; u.configured && u.ep[P_IN].busy && now_us() < until;) {
				ikdp_service();
			}
		} else {
			ikdp_tx_lost++;
		}
	} else {
		ikdp_tx_lost++;
	}
	ikdp_leave(quiet);
}

static void
icekdp_recv(void *pkt, unsigned int *len, unsigned int timeout_ms)
{
	uint64_t until;
	bool quiet;

	if (len == NULL) {
		return;
	}
	*len = 0;
	if (pkt == NULL || !ikdp_enter(&quiet)) {
		return;
	}
	for (until = now_us() + (uint64_t)(timeout_ms != 0 ? timeout_ms : 1) * 1000; ikdp_wait_len == 0 && now_us() < until;) {
		ikdp_service();
	}
	if (ikdp_wait_len != 0) {
		memcpy(pkt, u.dma + KDP_WAIT_OFF, ikdp_wait_len);      /* KDP's buffer is KDP_MAXPACKET = ICEKDP_MAX_FRAME */
		*len = ikdp_wait_len;
		ikdp_wait_len = 0;
		ikdp_rx++;
	}
	ikdp_leave(quiet);
}

/* from the USB thread once the gadget runs */
static void
ikdp_start(void)
{
	uint32_t want = 0;
	boolean_t restricted;

	if (!PE_parse_boot_argn("icekdp_usb", &want, sizeof(want)) || want != 1 || u.dma == NULL) {
		return;
	}
	ikdp_reader.bytes = u.dma + KDP_RX_OFF;
	ikdp_reader.used = 0;
	restricted = kernel_debugging_restricted();
	ikdp_on = 1;
	kdp_register_send_receive(icekdp_send, icekdp_recv);
	note("iceusb: kdp: this console is KDP's transport (icekdp_usb=1): debug=%#x, debugging %s; the line \"kdp\" enters "
	    "the debugger, and a panic waits for lldb (PC: kdp-usb-bridge.py, then lldb kdp-remote)\n", debug_boot_arg,
	    restricted ? "restricted (KDP took nothing)" : debug_boot_arg == 0 ? "off (no debug=: KDP took nothing)" : "allowed");
}

/* the ring to the bulk IN; returns the bytes handed to the controller (USB1: the wait tiers count them as activity) */
static uint32_t
pump(void)
{
	uint8_t *in = u.dma + IN_OFF;
	uint32_t n = 0, mps = u.high_speed ? 512 : 64;
	uint64_t drops;

	if (!u.configured) {
		return 0;
	}
	if (ikdp_on) {
		ikdp_reader.used = 0;            /* K2 D7: the IN buffer is the console's again */
		ikdp_wait_len = 0;
	}
	if (!u.ep[P_OUT].busy) {
		xfer_start(P_OUT, OUT_OFF, OUT_BYTES, T_NORMAL, false);
	}
	if (u.ep[P_IN].busy) {
		return 0;
	}
	drops = ring_drops;
	if (drops != drops_told) {
		n = (uint32_t)snprintf((char *)in, 64, "\n[iceusb: %llu bytes dropped]\n", drops - drops_told);
		drops_told = drops;
	}
	n += ring_take(in + n, IN_BYTES - n);
	if (n != 0) {
		/* a transfer that ends on a packet boundary gets a zero-length packet: the host's read completes now */
		xfer_start(P_IN, IN_OFF, n, T_NORMAL, n % mps == 0);
	}
	return n;
}

static void
monitor_byte(uint8_t c)
{
	if (hakios_icequiet(ICEQUIET_USBCON)) {
		return;         /* QUIET8: an installed system takes no monitor or keyboard command from the port */
	}
	if (c != '\r' && c != '\n') {
		if (u.mon_len < sizeof(u.mon) - 1) {
			u.mon[u.mon_len++] = (char)c;
		}
		return;
	}
	if (u.mon_len == 0) {
		return;
	}
	u.mon[u.mon_len] = 0;
	if (u.mon[0] == '!') {
		/* a keyboard command: to the HID front's ring (it takes a mutex: not from the quiesce), then wiped here */
		u.hid_lines++;
#if defined(XNU_TARGET_OS_OSX)
		if (!u.quiet) {
			iceland_hid_line(u.mon + 1);
		}
#endif
		memset(u.mon, 0, sizeof(u.mon));
	} else {
		u.mon_cmd = strcmp(u.mon, "usb") == 0 ? 1 : strcmp(u.mon, "help") == 0 ? 2 : strcmp(u.mon, "kdp") == 0 ? 4 : 3;
	}
	u.mon_len = 0;
}

/* the host's port closed, or the bus went away: nothing the keyboard commands hold stays pressed */
static void
hid_closed(void)
{
#if defined(XNU_TARGET_OS_OSX)
	if (!u.quiet) {
		iceland_hid_port_closed();
	}
#endif
}

static void
bulk_complete(uint32_t phys)
{
	volatile uint32_t *t = (volatile uint32_t *)(void *)(u.dma + TRB_OFF(phys));
	uint32_t got;

	dma_sync(TRB_OFF(phys), 32);
	if (!u.ep[phys].busy || (t[3] & TRB_HWO)) {
		u.stale++;
		return;
	}
	u.ep[phys].busy = 0;
	if (phys == P_IN) {
		u.in_bytes += u.ep[phys].posted;
	} else if (phys == P_OUT) {
		got = (t[2] & 0xffffff) <= u.ep[phys].posted ? u.ep[phys].posted - (t[2] & 0xffffff) : 0;
		dma_sync(OUT_OFF, OUT_BYTES);
		u.out_bytes += got;
		for (uint32_t i = 0; i < got; i++) {
			if (ikdp_inside) {
				ikdp_byte(u.dma[OUT_OFF + i]);  /* K2 D7: inside KDP the PC's bytes are frames */
			} else {
				monitor_byte(u.dma[OUT_OFF + i]);
			}
		}
	}
}

/* ---- EP0 (the SETUP / DATA / STATUS stages) ---------------------------------------------------------------------- */
enum { R_STALL, R_NONE, R_IN, R_OUT };

static uint32_t
dispatch(const uint8_t *s, uint32_t *len)
{
	uint8_t type = s[0], req = s[1], *d = u.dma + EP0_OFF;
	uint16_t value = (uint16_t)(s[2] | s[3] << 8), index = (uint16_t)(s[4] | s[5] << 8), length = (uint16_t)(s[6] | s[7] << 8);
	bool in = (type & 0x80) != 0;

	*len = 0;
	if ((type & 0x60) == 0x00) {
		switch (req) {
		case 0x00:                              /* GET_STATUS */
			if (!in || length < 2) {
				return R_STALL;
			}
			d[0] = (type & 0x1f) == 0 ? 1 : 0;      /* self powered */
			d[1] = 0;
			*len = 2;
			return R_IN;
		case 0x01:                              /* CLEAR_FEATURE */
		case 0x03:                              /* SET_FEATURE */
			if (in || length) {
				return R_STALL;
			}
			if ((type & 0x1f) == 2 && value == 0) {         /* ENDPOINT_HALT on one of ours */
				uint32_t phys = ((index & 0xf) << 1) | ((index >> 7) & 1);

				if (phys < 2 || phys >= NPHYS || phys == 2 || !u.configured) {
					return phys < 2 ? R_NONE : R_STALL;
				}
				if (req == 0x01) {
					xfer_end(phys);
				}
				cmd(phys, req == 0x01 ? C_CLRSTALL : C_SETSTALL, 0, 0, 0, NULL);
				return R_NONE;
			}
			return (type & 0x1f) == 0 && value == 1 ? R_NONE : R_STALL;
		case 0x05:                              /* SET_ADDRESS: DCFG now, before the status stage (Linux ep0.c:607-626) */
			if (in || length || value > 127) {
				return R_STALL;
			}
			wr(DWC(DCFG), (rd(DWC(DCFG)) & ~(0x7fu << 3)) | ((uint32_t)value << 3));
			u.pend_addr = 1;
			u.new_addr = (uint8_t)value;
			return R_NONE;
		case 0x06:                              /* GET_DESCRIPTOR */
			if (!in) {
				return R_STALL;
			}
			switch (value >> 8) {
			case 1:
				memcpy(d, d_device, sizeof(d_device));
				*len = sizeof(d_device);
				break;
			case 2:
				*len = config_descriptor(d, 2, u.high_speed);
				break;
			case 3:
				*len = string_descriptor(d, value & 0xff);
				break;
			case 6:                         /* device qualifier */
				memcpy(d, d_device, 10);
				d[0] = 10; d[1] = 6; d[8] = 1; d[9] = 0;
				*len = 10;
				break;
			case 7:                         /* other speed configuration */
				*len = config_descriptor(d, 7, !u.high_speed);
				break;
			default:
				break;
			}
			return *len != 0 ? R_IN : R_STALL;
		case 0x08:                              /* GET_CONFIGURATION */
			if (!in || length < 1) {
				return R_STALL;
			}
			d[0] = u.configured;
			*len = 1;
			return R_IN;
		case 0x09:                              /* SET_CONFIGURATION: endpoints now, transfers after the status stage */
			if (in || length || value > 1 || u.address == 0) {
				return R_STALL;
			}
			unconfigure();
			if (value == 1 && !configure()) {
				return R_STALL;
			}
			u.pend_cfg = 1;
			u.new_cfg = (uint8_t)value;
			return R_NONE;
		case 0x0a:                              /* GET_INTERFACE */
			if (!in || length < 1 || index > 1 || !u.configured) {
				return R_STALL;
			}
			d[0] = 0;
			*len = 1;
			return R_IN;
		case 0x0b:                              /* SET_INTERFACE: alternate 0 only */
			return in || length || index > 1 || value != 0 || !u.configured ? R_STALL : R_NONE;
		default:
			return R_STALL;
		}
	}
	if ((type & 0x7f) == 0x21 && index == 0) {      /* CDC-ACM (PSTN) requests to the communications interface */
		switch (req) {
		case 0x20:                              /* SET_LINE_CODING */
			if (in || length < 7 || length > 64) {
				return R_STALL;
			}
			u.out_line_coding = 1;
			*len = length;
			return R_OUT;
		case 0x21:                              /* GET_LINE_CODING */
			if (!in || length == 0) {
				return R_STALL;
			}
			memcpy(d, u.line_coding, 7);
			*len = 7;
			return R_IN;
		case 0x22:                              /* SET_CONTROL_LINE_STATE (bit 0 DTR) */
		case 0x23:                              /* SEND_BREAK */
			if (in || length) {
				return R_STALL;
			}
			if (req == 0x22) {
				if ((u.line_state & 1) && !(value & 1)) {
					hid_closed();
				}
				u.line_state = value;
			}
			return R_NONE;
		default:
			return R_STALL;
		}
	}
	return R_STALL;
}

static void
setup_stage(void)
{
	uint8_t s[8];
	uint32_t n, kind, length;

	dma_sync(SETUP_OFF, 8);
	for (uint32_t i = 0; i < 8; i++) {
		s[i] = u.dma[SETUP_OFF + i];
	}
	u.setups++;
	length = (uint32_t)(s[6] | s[7] << 8);
	u.pend_addr = u.pend_cfg = u.out_line_coding = 0;
	kind = dispatch(s, &n);
	if (u.setups_noted < 24) {
		u.setups_noted++;
		note("iceusb: setup %02x %02x %04x %04x %u -> %s %u\n", s[0], s[1], s[2] | s[3] << 8, s[4] | s[5] << 8, length,
		    kind == R_STALL ? "stall" : kind == R_NONE ? "status" : kind == R_IN ? "in" : "out", n);
	}
	switch (kind) {
	case R_STALL:
		stall_restart();
		return;
	case R_NONE:
		u.three_stage = 0;
		u.status_phys = 1;
		u.phase = PH_WAIT_STATUS;
		return;
	case R_IN:
		if (n > length) {
			n = length;
		}
		u.three_stage = 1;
		u.data_phys = 1;
		u.status_phys = 0;
		u.phase = PH_DATA;
		/* an IN reply shorter than wLength that ends on a packet boundary needs a zero-length packet */
		if (!xfer_start(1, EP0_OFF, n, T_DATA, n < length && n != 0 && n % u.mps == 0)) {
			stall_restart();
		}
		return;
	default:
		u.three_stage = 1;
		u.data_phys = 0;
		u.status_phys = 1;
		u.phase = PH_DATA;
		if (!xfer_start(0, EP0_OFF, (n + u.mps - 1) / u.mps * u.mps, T_DATA, false)) {
			stall_restart();
		}
		return;
	}
}

static void
status_done(void)
{
	if (u.pend_addr) {
		u.address = u.new_addr;
	}
	if (u.pend_cfg) {
		u.configured = u.new_cfg;
		if (u.configured) {
			note("iceusb: configured (%s speed): the console streams\n", u.high_speed ? "high" : "full");
		}
	}
	u.pend_addr = u.pend_cfg = 0;
}

static void
ep0_event(uint32_t phys, uint32_t type, uint32_t status)
{
	volatile uint32_t *t = (volatile uint32_t *)(void *)(u.dma + TRB_OFF(phys));

	if (type == 1) {                                /* XferComplete */
		dma_sync(TRB_OFF(phys), 32);
		if (!u.ep[phys].busy || (t[3] & TRB_HWO)) {
			u.stale++;
			return;
		}
		u.ep[phys].busy = 0;
		u.ep0_since = now_us();
		switch (u.phase) {
		case PH_SETUP:
			if (phys == 0) {
				setup_stage();
			}
			return;
		case PH_DATA:
			if ((t[2] >> 28) == 2) {        /* SETUP pending: the host gave up on this request */
				arm_setup();
				return;
			}
			if (phys != u.data_phys) {
				u.stale++;
				return;
			}
			if (phys == 0 && u.out_line_coding) {
				dma_sync(EP0_OFF, 64);
				memcpy(u.line_coding, u.dma + EP0_OFF, 7);
			}
			u.phase = PH_WAIT_STATUS;
			return;
		case PH_STATUS:
			if (phys == u.status_phys) {
				status_done();
				arm_setup();
			}
			return;
		default:
			u.stale++;
			return;
		}
	}
	if (type != 3) {                                /* XferNotReady: status 1 data stage, 2 status stage */
		return;
	}
	if ((status & 3) == 1 && u.phase == PH_DATA && phys != u.data_phys) {
		stall_restart();
		return;
	}
	if ((status & 3) == 2 && (u.phase == PH_WAIT_STATUS || u.phase == PH_DATA)) {
		u.ep0_since = now_us();
		if (phys != u.status_phys) {
			stall_restart();
			return;
		}
		if (u.phase == PH_DATA) {
			xfer_end(u.data_phys);          /* a short data stage: the host moved on */
		}
		u.phase = PH_STATUS;
		if (!xfer_start(phys, ZERO_OFF, 0, u.three_stage ? T_STATUS3 : T_STATUS2, false)) {
			stall_restart();
		}
	}
}

static void
bus_reset(bool rearm)
{
	unconfigure();
	xfer_end(0);
	xfer_end(1);
	wr(DWC(DCFG), rd(DWC(DCFG)) & ~(0x7fu << 3));
	u.address = 0;
	u.pend_addr = u.pend_cfg = 0;
	if (u.line_state & 1) {
		hid_closed();
	}
	u.line_state = 0;
	u.phase = PH_IDLE;
	if (u.resets + u.disconnects <= 8) {
		u.trace_left = u.trace;
	}
	if (rearm) {
		arm_setup();
	}
}

static void
handle(uint32_t e)
{
	uint32_t phys, type;

	u.events++;
	if (u.trace_left != 0) {
		u.trace_left--;
		note("iceusb: ev %08x phase %u busy %u/%u dsts %08x\n", e, u.phase, u.ep[0].busy, u.ep[1].busy, rd(DWC(DSTS)));
	}
	if (e & 1) {
		if ((e >> 1) & 0x7f) {
			return;
		}
		switch ((e >> 8) & 0xf) {
		case 0:                                 /* disconnect */
			u.disconnects++;
			bus_reset(false);
			break;
		case 1:                                 /* USB reset */
			u.resets++;
			bus_reset(true);
			break;
		case 2:                                 /* connect done */
			u.connects++;
			u.high_speed = (rd(DWC(DSTS)) & 7) == 0;
			u.mps = 64;
			ep_config(0, E_CONTROL, 64, true, 0);
			ep_config(1, E_CONTROL, 64, true, 0);
			if (!u.ep[0].busy && !u.ep[1].busy) {
				arm_setup();
			}
			break;
		case 9:                                 /* erratic error */
		case 11:                                /* event buffer overflow */
			note("iceusb: device event %u (dsts %08x)\n", (e >> 8) & 0xf, rd(DWC(DSTS)));
			break;
		default:
			break;
		}
		return;
	}
	phys = (e >> 1) & 0x1f;
	type = (e >> 6) & 0xf;
	if (phys < 2) {
		ep0_event(phys, type, (e >> 12) & 0xf);
	} else if (phys < NPHYS && type == 1) {
		bulk_complete(phys);
	}
}

static uint32_t
poll_events(void)
{
	uint32_t count = rd(DWC(GEVNTCOUNT)) & 0xfffc, done = 0;

	if (count == 0) {
		return 0;
	}
	if (count > EV_BYTES) {
		count = EV_BYTES;
	}
	dsb();
	dma_sync(EV_OFF, EV_BYTES);
	for (; done < count; done += 4) {
		uint32_t e = *(volatile uint32_t *)(void *)(u.dma + EV_OFF + u.ev_pos);

		u.ev_pos = (u.ev_pos + 4) % EV_BYTES;
		handle(e);
	}
	wr(DWC(GEVNTCOUNT), count);
	return count / 4;
}

static void set_bits(vm_offset_t r, uint32_t clear, uint32_t set);   /* below (S16-K5 C2-M04 uses it in tick) */
/* the EP0 watchdog and, while no host has reset the bus, a state line every 20 s (at most 6) */
static void
tick(void)
{
	uint64_t now = now_us();

	if ((u.phase == PH_DATA || u.phase == PH_WAIT_STATUS || u.phase == PH_STATUS) && now - u.ep0_since > 1000000) {
		note("iceusb: EP0 stuck in phase %u for 1 s: SETUP again\n", u.phase);
		xfer_end(0);
		xfer_end(1);
		arm_setup();
	} else if (u.phase == PH_SETUP && !u.ep[0].busy && now - u.ep0_since > 100000) {
		arm_setup();
	}
	if (!u.configured && u.snaps < 6 && now - u.last_snap > 20000000) {
		u.last_snap = now;
		u.snaps++;
		note("iceusb: not configured after %llu s: resets %u connects %u setups %u dsts %08x dctl %08x evcount %08x\n",
		    (now - u.run_at) / 1000000, u.resets, u.connects, u.setups, rd(DWC(DSTS)), rd(DWC(DCTL)),
		    rd(DWC(GEVNTCOUNT)));
		/*
		 * S16-K5 C2-M04 (= OB-X14), boot-arg icecons_rearm (code default 1, =0 off: the census alone as before). The 0-byte USB console
		 * (NIGHT-RESULTS: the PC's capture is empty on some boots, only the bootloader log is left): the census above says what the
		 * core saw; at the third line (60 s, the PC has not configured us) ONE soft disconnect is done: RUN_STOP off, the core halts,
		 * 50 ms, RUN_STOP on again, so a host that gave up on the first enumeration (or never saw the attach) sees a fresh connect.
		 * Only in the device role (RUN_STOP set: the host role clears it), once per boot, never when a host is configured. The ring
		 * keeps every line meanwhile. Method: Linux dwc3 gadget pullup (dwc3_gadget_run_stop, linux a2e1ea44 gadget.c: DCTL.RUN_STOP
		 * off, wait for DEVCTRLHLT, on); the delay is ours. icequiet=1 turns off family 0x40 (this console carries no log then).
		 */
		if (u.snaps == 3 && !u.rearmed && (rd(DWC(DCTL)) & RUN_STOP)) {
			static int rearm_on = -1;

			if (rearm_on < 0) {
				uint32_t v = 1;

				(void)PE_parse_boot_argn("icecons_rearm", &v, sizeof(v));
				rearm_on = v != 0;
			}
			if (rearm_on == 1) {
				uint64_t until;

				u.rearmed = true;
				set_bits(DWC(DCTL), RUN_STOP, 0);
				wait_bits(DWC(DSTS), DEVCTRLHLT, DEVCTRLHLT, 100000, 100);
				for (until = now_us() + 50000; now_us() < until;) {
				}
				set_bits(DWC(DCTL), 0, RUN_STOP);
				(void)wait_bits(DWC(DSTS), DEVCTRLHLT, 0, 100000, 100);
				note("iceusb: icecons_rearm=1: not configured after 60 s (resets %u connects %u): one soft disconnect / connect done, dsts %08x\n",
				    u.resets, u.connects, rd(DWC(DSTS)));
			}
		}
	}
}

static void
status_line(void)
{
	note("iceusb: usb: %s, address %u, line %x, events %u resets %u connects %u setups %u stalls %u errors %u stale %u, "
	    "in %llu B out %llu B, ring %u B, dropped %llu B, dsts %08x, keyboard lines %u\n",
	    u.configured ? "configured" : "not configured",
	    u.address, u.line_state, u.events, u.resets, u.connects, u.setups, u.stalls, u.cmd_errors, u.stale, u.in_bytes,
	    u.out_bytes, ring_used(), ring_drops, rd(DWC(DSTS)), u.hid_lines);
}

/* ---- bring-up ------------------------------------------------------------------------------------------------------ */
/*
 * W13 (23 Dec 2026, survey/iceland-twin-2026-12-23 OURS-WRONG.md W13, notes/kernel.md 13): both buffers (here and xhci_start)
 * asked first for pages below 4 GiB. On the tablet the kernel's memory window begins far above 4 GiB (0x8c0004000 in our starts;
 * 0x886000000 is the other port's figure; usb-9, CONFIRM-2), nothing below 4 GiB is in the page list, so that search always
 * failed after a full scan and two zone_gc clean-ups: ten "vm_page_find_contiguous" lines and 0.6 to 98 ms (58 ms in 7.19:
 * 41.176 to 41.234 s; 0.6, 0.6, 75, 84 and 98 ms in five stored starts); the second ask (anywhere) is what always ran. Now the
 * low ask is made only when the kernel's window (gPhysBase) begins below 4 GiB (QEMU's virt). If later work adds pages below
 * 4 GiB, not asking there stays right: the USB buffers then do not take the memory just won back. Word iceusb_dma4g (code default 0; =1: ask below
 * 4 GiB first always, as before). The line "iceusb: DMA ..." says whether the low ask was made.
 */
extern unsigned long gPhysBase;

static bool
dma_low_first(void)
{
	static int word = -1;

	if (word < 0) {
		uint32_t w = 0;

		(void)PE_parse_boot_argn("iceusb_dma4g", &w, sizeof(w));
		word = w != 0;
	}
	return word != 0 || (uint64_t)gPhysBase < (1ull << 32);
}

static bool
dma_alloc(void)
{
	vm_offset_t va = 0;
	uint64_t ctr = __builtin_arm_rsr64("CTR_EL0");

	u.line = 4u << ((ctr >> 16) & 0xf);
	/* below 4 GiB when the kernel has pages there (whatever the bank's VA64 is); anywhere else otherwise (W13: not asked then) */
	if ((!dma_low_first() || kmem_alloc_contig(kernel_map, &va, DMA_BYTES, 0, 0xfffff, 0, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
	    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) &&
	    kmem_alloc_contig(kernel_map, &va, DMA_BYTES, 0, 0, 0, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
	    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		return false;
	}
	u.dma = (uint8_t *)va;
	u.dma_pa = kvtophys(va);
	if (u.dma_pa == 0 || kvtophys(va + DMA_BYTES - 1) != u.dma_pa + DMA_BYTES - 1) {
		return false;
	}
	bzero(u.dma, DMA_BYTES);
	dma_sync(0, DMA_BYTES);
	return true;
}

/* GDSC on, the block reset, the branch clocks and the reference clock (Linux's order: dwc3-qcom.c:949-963) */
static bool
power_up(void)
{
	static const uint32_t branches[] = { G_CFG_NOC, G_AGGRE, G_MASTER, G_SLEEP, G_UTMI };
	uint32_t v = rd(GCC(G_GDSCR));

	if (u.steps & 4) {
		if ((v & 1) || !(v & (1u << 31))) {
			wr(GCC(G_GDSCR), v & ~1u);
			dsb();
			if (!wait_bits(GCC(G_CFG_GDSCR), 1u << 16, 1u << 16, 5000, 10) &&
			    !wait_bits(GCC(G_GDSCR), 1u << 31, 1u << 31, 1000, 10)) {
				note("iceusb: the GDSC does not power up (%08x %08x)\n", rd(GCC(G_GDSCR)), rd(GCC(G_CFG_GDSCR)));
				return false;
			}
		}
	}
	if (u.steps & 1) {
		wr(GCC(G_BCR), rd(GCC(G_BCR)) | 1u);
		dsb();
		delay(20);
		wr(GCC(G_BCR), rd(GCC(G_BCR)) & ~1u);
		dsb();
		delay(20);
	} else if (rd(GCC(G_BCR)) & 1u) {
		wr(GCC(G_BCR), rd(GCC(G_BCR)) & ~1u);
		dsb();
	}
	if (u.steps & 4) {
		for (uint32_t i = 0; i < sizeof(branches) / sizeof(branches[0]); i++) {
			v = rd(GCC(branches[i]));
			if (!(v & 1u)) {
				wr(GCC(branches[i]), v | 1u);
				dsb();
			}
			/* a voted branch under hardware gating may read off: Linux does not wait for it either */
			if (!(rd(GCC(branches[i])) & 2u) &&
			    !wait_bits(GCC(branches[i]), 1u << 31, 0, 10000, 10)) {
				note("iceusb: GCC branch %#x stays off (%08x)\n", 0x39000u + branches[i], rd(GCC(branches[i])));
				return false;
			}
		}
		if (!(rd(u.tcsr + T_USB2_CLKREF) & 1u)) {
			wr(u.tcsr + T_USB2_CLKREF, rd(u.tcsr + T_USB2_CLKREF) | 1u);
			dsb();
			delay(10);
		}
	}
	u.powered = clocks_on();
	return u.powered;
}

/* the M31 eUSB2 PHY: its reset, then its tables, each written and read back (Linux m31 :191-225) */
static void
phy_init(void)
{
	uint32_t bad = 0;

	wr(u.qusb, rd(u.qusb) | 1u);
	dsb();
	delay(10);
	wr(u.qusb, rd(u.qusb) & ~1u);
	dsb();
	delay(10);
	for (uint32_t i = 0; i < sizeof(m31_seq) / sizeof(m31_seq[0]); i++) {
		vm_offset_t r = M31(m31_seq[i][0]);

		if (m31_seq[i][1] == 0) {
			continue;                       /* UH8's row, off */
		}
		wr(r, (rd(r) & ~m31_seq[i][1]) | m31_seq[i][2]);
		dsb();
		if ((rd(r) & m31_seq[i][1]) != m31_seq[i][2]) {
			bad++;
		}
	}
	note("iceusb: M31 PHY init: %u readback differences; ctrl0 %08x ctrl5 %08x common0 %08x ctrl2 %08x cfg0 %08x\n", bad,
	    rd(M31(0x3c)), rd(M31(0x50)), rd(M31(0x54)), rd(M31(0x64)), rd(M31(0x94)));
	if (m31_seq[M31_HSD][1] != 0) {
		note("iceusbh: m31: HS_DISCONNECT_EN_TX in the reset table (after SIDDQ 0, before POR 0): 0x1bc %08x\n",
		    rd(M31(0x1bc)));
	}
}

static void
set_bits(vm_offset_t r, uint32_t clear, uint32_t set)
{
	wr(r, (rd(r) & ~clear) | set);
	dsb();
}

static bool
core_init(void)
{
	uint32_t id = u.snpsid >> 16, waited = 0, v, nump, ram;
	bool dwc31 = id != 0x5533;

	/* halt whatever runs (U-Boot left RUN_STOP clear; a reset block reads halted anyway) */
	if (rd(DWC(DCTL)) & RUN_STOP) {
		set_bits(DWC(DCTL), RUN_STOP, 0);
		wait_bits(DWC(DSTS), DEVCTRLHLT, DEVCTRLHLT, 100000, 100);
	}
	wr(DWC(DEVTEN), 0);
	wr(DWC(GEVNTSIZ), 1u << 31);
	/* the UTMI clock as the PIPE clock: high speed only, no QMP PHY (dwc3-qcom.c:668-685, at the glue's probe :994-995) */
	set_bits(QS(QS_GENERAL), 0, 1u << 8);
	delay(100);
	set_bits(QS(QS_GENERAL), 0, 1u << 0 | 1u << 3);
	delay(100);
	set_bits(QS(QS_GENERAL), 1u << 8, 0);
	/*
	 * Linux's core init order (core.c:1358-1387): the PHY interface set up (both suspend controls off: DT quirks
	 * dis_u2_susphy, dis_enblslpm; the USB3 side too, as PianoDwc3), the PHY initialised, then the soft reset -- with the
	 * device role set first (PianoDwc3: no device soft reset outside the device role).
	 */
	set_bits(DWC(GCTL), 3u << 12, 2u << 12);
	set_bits(DWC(GUSB2PHYCFG), 1u << 6 | 1u << 8, 0);
	set_bits(DWC(GUSB3PIPECTL), 1u << 17, 0);
	if (u.steps & 2) {
		phy_init();
	}
	delay(1000);
	wr(DWC(DCTL), (rd(DWC(DCTL)) & ~(RUN_STOP | 0xfu << 5)) | CSFTRST);
	while (rd(DWC(DCTL)) & CSFTRST) {
		if (waited >= (dwc31 ? 200000u : 100000u)) {
			note("iceusb: soft reset did not finish (dctl %08x)\n", rd(DWC(DCTL)));
			return false;
		}
		delay(dwc31 ? 20000 : 10);
		waited += dwc31 ? 20000 : 10;
	}
	if (dwc31) {
		delay(50000);
	}
	set_bits(DWC(GUSB2PHYCFG), 1u << 6 | 1u << 8, 0);
	set_bits(DWC(GUSB3PIPECTL), 1u << 17, 0);
	/* global control as Linux sets it for a device (core.c:1026-1068): no scale-down, clock gating on with PWROPT_CLK */
	v = rd(DWC(GCTL)) & ~(3u << 12 | 3u << 4 | 1u << 1);
	if (((rd(DWC(GHWPARAMS1)) >> 24) & 3) == 1) {
		v &= ~1u;
	}
	wr(DWC(GCTL), v | 2u << 12);
	/* event buffer 0, polled (its interrupt masked) */
	wr(DWC(GEVNTADRLO), (uint32_t)(u.dma_pa + EV_OFF));
	wr(DWC(GEVNTADRHI), (uint32_t)((u.dma_pa + EV_OFF) >> 32));
	wr(DWC(GEVNTSIZ), 1u << 31 | EV_BYTES);
	v = rd(DWC(GEVNTCOUNT)) & 0xfffc;
	if (v != 0) {
		wr(DWC(GEVNTCOUNT), v);
	}
	u.ev_pos = 0;
	/* high speed, address 0, NUMP from the RX FIFO (gadget.c:2956-2972), no LPM (usb2-gadget-lpm-disable) */
	ram = (rd(DWC(GHWPARAMS7)) >> 16) * ((rd(DWC(GHWPARAMS0)) >> 8) & 0xff) / 8;
	nump = ram > 40 ? (ram - 40) / 1024 : 1;
	nump = nump < 1 ? 1 : nump > 16 ? 16 : nump;
	set_bits(DWC(DCFG), 7u | 0x7fu << 3 | 0x1fu << 17 | 1u << 22, nump << 17);
	u.mps = 64;
	u.high_speed = 1;
	if (!cmd(0, C_STARTCFG, 0, 0, 0, NULL) || !ep_config(0, E_CONTROL, 64, false, 0) ||
	    !ep_config(1, E_CONTROL, 64, false, 0)) {
		return false;
	}
	for (uint32_t p = 0; p < NPHYS; p++) {
		if (!cmd(p, C_XFERRES, 1, 0, 0, NULL)) {
			return false;
		}
	}
	wr(DWC(DALEPENA), 3);
	wr(DWC(DEVTEN), 1u << 0 | 1u << 1 | 1u << 2 | 1u << 9);  /* disconnect, reset, connect done, erratic error */
	note("iceusb: core %08x reset in %u us; gctl %08x dcfg %08x u2phy %08x u3pipe %08x nump %u\n", u.snpsid, waited,
	    rd(DWC(GCTL)), rd(DWC(DCFG)), rd(DWC(GUSB2PHYCFG)), rd(DWC(GUSB3PIPECTL)), nump);
	/* the VBUS / session override, without which the core sees no attach (dwc3-qcom.c:252-258) */
	set_bits(QS(QS_SS_PHY), 0, 1u << 24);
	set_bits(QS(QS_HS_PHY), 0, 1u << 20 | 1u << 28);
	u.trace_left = u.trace;
	arm_setup();
	set_bits(DWC(GUSB3PIPECTL), 0, 1u << 17);      /* the USB3 side may suspend now (gadget.c:3071; dis_u2 keeps USB2's off) */
	set_bits(DWC(DCTL), 0xfu << 1 | 0xfu << 5 | 0xfu << 9, RUN_STOP);
	if (!wait_bits(DWC(DSTS), DEVCTRLHLT, 0, 100000, 100)) {
		note("iceusb: the core did not leave halt (dsts %08x)\n", rd(DWC(DSTS)));
	}
	u.run_at = u.last_snap = now_us();
	return true;
}

static bool
bring_up(void)
{
	uint64_t midr = __builtin_arm_rsr64("MIDR_EL1");

	if (((midr >> 24) & 0xff) != 0x51) {
		note("iceusb: not the tablet (MIDR %llx is not a Qualcomm core): no hardware is touched\n", midr);
		return false;
	}
	u.gcc = map4k(GCC_USB_PA);
	u.qusb = map4k(GCC_QUSB2_PA);
	u.tcsr = map4k(TCSR_PA);
	u.m31 = map4k(M31_PA);
	u.dwc = map4k(DWC_PA);
	u.qs = map4k(QS_PA);
	if (!u.gcc || !u.qusb || !u.tcsr || !u.m31 || !u.dwc || !u.qs) {
		note("iceusb: cannot map the registers\n");
		return false;
	}
	census("as found");
	if (u.smmu) {
		smmu_census();
	}
	if (u.level == 2) {
		note("iceusb: iceusb=2: census only, nothing written\n");
		return false;
	}
	if (!dma_alloc()) {
		note("iceusb: no %u bytes of contiguous memory\n", DMA_BYTES);
		return false;
	}
	if (!power_up()) {
		census("power-up failed");
		return false;
	}
	u.snpsid = rd(DWC(GSNPSID));
	if ((u.snpsid >> 16) != 0x5533 && (u.snpsid >> 16) != 0x3331 && (u.snpsid >> 16) != 0x3332) {
		note("iceusb: GSNPSID %08x is not a DWC_usb3x core\n", u.snpsid);
		return false;
	}
	note("iceusb: DMA %#llx + %#x (line %u B; below 4 GiB asked first: %s); bring-up steps %#x\n", u.dma_pa, DMA_BYTES, u.line,
	    dma_low_first() ? "yes" : "no, the kernel's window begins above 4 GiB (iceusb_dma4g=1: ask)", u.steps);
	return core_init();
}

/*
 * ---- lane E (24 Nov): the host role, iceusbh= HOST / HID / OTG / QEMU (bsd/dev/hakios_iceland_usbh.h) ------------------
 * Off unless iceusbh= has 0x04 (with iceusb=1) or 0x40 (QEMU): nothing below runs, maps or allocates otherwise.
 * The console: the host role takes the port the console uses, so it is entered only while no computer holds the console
 * (not configured for 15 s, and never in the first 60 s of this thread), or, with OTG, when UCSI says a peripheral is on
 * the cable (never with a computer: partner DFP). The console's ring (256 KB) keeps every line meanwhile; back in the
 * device role (iceusbh_back s, default 120, or the cable) the PC gets them all. keep_words=iceusbh also keeps them in the
 * loader log that reset-after hands to the ESP.
 * The role change (Linux facts, linux a2e1ea44d3c3: dwc3-qcom.c:252-263 the VBUS/session override off for the host,
 * :865-916; core.c (GCTL PRTCAPDIR 1 host / 2 device, the core soft reset GCTL bit 11); phy-qcom-eusb2-repeater.c:15-26,
 * 197-221 (host: FORCE_EN_5 0xe8 = FORCE_VAL_5 0xed = bit 6, the 19.2 MHz clock; device: 0); pmih0108-kaanapali.dtsi:
 * 63-96 (the repeater at 0xfd00 of PMIH0108, spmi_bus1 SID 7 -> PPID 0x7fd); kaanapali.dtsi:5001-5071 (the quirks:
 * dis_u2_susphy, dis_enblslpm). The order of the switch follows UniXNU QcomDwc3 setCoreRole (BSD-2-Clause-Patent,
 * QcomDwc3.cpp:665-684): GCTL soft reset 100 ms, PRTCAPDIR, the PHY suspend bits off, then the repeater.
 * The host controller is our own, polled, from the xHCI specification (rev 1.2: capability / operational / runtime
 * registers, the TRB and context layouts, the command, transfer and event rings): reset, one event ring, a command ring,
 * DCBAA and scratchpads, then per connected port a reset, Enable Slot, Address Device, the device and configuration
 * descriptors; with HID a boot keyboard's (mouse's) interrupt endpoint, its reports turned into IcelandHid lines. 64-bit
 * registers high half first (Linux's dwc3 host: write-64-hi-lo-quirk; QcomDwc3 XHCI_WRITE64). DMA as the gadget's:
 * physically contiguous kernel pages, clean+invalidate at every hand-over (Apple's own xHCI does no cache maintenance:
 * that is why this lane does not start AppleUSBXHCI on the tablet yet -- see runs/laneE/REPORT.md).
 * Hardware written, only in the host role: DWC3 GCTL / GUSB2PHYCFG / GUSB3PIPECTL / DCTL / DEVTEN / DALEPENA / GEVNT*,
 * QSCRATCH HS_PHY_CTRL bits 20 28 and SS_PHY_CTRL bit 24 (cleared; set again by the device init), the xHCI registers,
 * PMIH0108 0xfde8 / 0xfded (SPMI, only when the arbiter says the apps own PPID 0x7fd; else refused, logged).
 */
#include <sys/redwood_input.h>                  /* redwood_spmi_lock / unlock */
#include "hakios_iceland_usbh.h"
#include "hakios_iceland_usbh_smmu.h"           /* USBH-B: stream 0x40's identity context (rd / wr / dsb above) */

#define XHCI_PA        0x0a600000ULL           /* the DWC3's xHCI registers, 0x0000-0x7fff (DWC3_XHCI_REGS_END) */
#define H_BYTES         0x10000u
#define H_DCBAA         0x0000u
#define H_ERST          0x0800u
#define H_SPA           0x0840u                 /* the scratchpad array, up to 32 entries */
#define H_CMD           0x1000u                 /* rings: 64 TRBs, the last a link */
#define H_EP0           0x1400u
#define H_INT           0x1800u
#define H_BUF           0x1c00u                 /* control data, 1 KB */
#define H_EV            0x2000u                 /* the event ring: 256 TRBs */
#define H_IN            0x3000u                 /* input context */
#define H_DEV           0x4000u                 /* device context */
#define H_REP           0x5000u                 /* the interrupt endpoint's report */
#define H_SP            0x6000u                 /* scratchpad pages, at most 10 */
#define RING_TRBS       64u
#define EV_TRBS         256u
#define PPID_REPEATER   0x7fdu

static struct {
	uint32_t bits, back_s, at_s, enters, leaves, devs, reps, errs;
	int cable, partner;
	uint32_t cable_gen;
	bool in_host, qemu, spmi_ok, spmi_tried, forced;
	vm_offset_t x, op, rt, db, sobsv, schnv;
	uint8_t *mem;
	uint64_t pa, since, unconf, left;
	uint32_t caplen, ports, slots, csz, sp, line;
	uint32_t ci, cc, ei, ec, e0i, e0c, ini, inc;
	uint32_t slot, port, speed, mps0, dci, ifc, imps, kind;
	uint8_t last[8];
	uint32_t mx, my;
	uint32_t ev_cc, ev_slot, ev_type;
	uint64_t ev_ptr;
	uint32_t ev_res, psc;
	/* USBH-B (iceusbh 0x80): Apple's stack in the host role */
	int source;                             /* UCSI's power direction: 1 we source, 0 we sink, -1 unknown */
	bool apple, apple_in, sinkhost, ucsi_rule;       /* ucsi_rule: iceusb_ucsi (built in on) */
	uint64_t stale_at;                      /* U1-usb: since when the UCSI status is not fresh (us; 0 fresh) */
	uint32_t smmu_on, apple_fails, said_gate;
	uint32_t st[12], said_st[12], st_n;
	uint64_t st_at;
	struct iceusbh_gate gate;
	struct usbh_smmu sm;
	vm_offset_t sm_table;
	uint64_t sm_table_pa;
	/* USBH-D (0x800): the QMP USB3 PHY, GCC's USB3 PHY page, TLMM GPIO 60; up in this host role; the GDSC as found */
	vm_offset_t qmp, gcc5, tlmm60;
	bool ss;
	uint32_t ss_gdsc_found;
	/* DPX item 3 (iceusbh_ss_dp): USB3 beside 2-lane DP; ss_shared: this entry's USB3 PCS rides icedp's USB3DP com_init */
	bool ss_dp, ss_shared;
	/* DPX item 4 (iceusbh_ddr): the host role's USB DDR vote (MC0 only; hakios_iceland_cpu.c folds it in) */
	bool ddr;
	/* UH8: the PORTSC look (0x10000), GHWPARAMS1 said once */
	uint64_t ps_at;
	uint32_t ps_n;
	bool hw1_said;
	vm_offset_t llu;                        /* LLUCTL0's page (0x0a60d000), read only */
	/* UH9: GCTL soft reset skipped on this entry (0x4000), the DCTL reset's ms (0x20000; -1 none), the PORTSC trace (0x200000) */
	bool nogrst;
	int drst_ms;
	uint32_t tr_n, tr_ps[8];                /* UH10: 8 ports (QEMU's keyboard is on its port 5) */
	/* UH10 0x4000000: resumes this entry, the window (3000 ms), each port's last time in reset (PR) */
	uint32_t u3_n, u3ms;
	uint64_t pr_at[8];
	/* UP-usbdr (iceusb_drswap=1, default 0, not built in): a same-connection data-role swap and a refused host start; counters */
	bool drswap, dr_open, dr_away;
	uint32_t dr_gen, dr_swaps, dr_restarts, dr_refused, dr_clears, dr_spins, dr_said, dr_lines;
	uint64_t dr_loop_us;
	/* T8 (iceusbh_t8=1, default 0): the repeater's host list written at this entry, so the device list goes back at the leave */
	bool t8, t8_host;
	const char *t8_label;           /* usb-6: what the start and end lines name when the T8 list was asked for */
	/* T8's before / after numbers (always, every host entry): what the 5 s looks saw on the root ports */
	uint32_t he_looks, he_disc, he_csc, he_pec, he_occ, he_prc, he_plc, he_cec, he_pr, he_lerr0, he_lerr, he_hse;
	uint32_t he_ps[16], he_sts;     /* usb-1: each root port's PORTSC and USBSTS at the last look (a bit counts when it goes 0 -> 1) */
	uint32_t he_li[16];             /* usb-3: each port's link error count (PORTLI 15:0) at the last look */
	bool he_on;                     /* between the start and the end line of a host entry */
} h;

void
hakios_iceland_usbh_cable(int wants_host, int partner, uint32_t generation, int source)
{
	h.partner = partner;
	h.cable_gen = generation;
	os_atomic_store(&h.source, source, release);
	os_atomic_store(&h.cable, wants_host, release);
}

#define XR(o)   rd(h.x + (o))
#define OPR(o)  (h.op + (o))
#define RTR(o)  (h.rt + (o))

static void
w64(vm_offset_t a, uint64_t v)
{
	if (h.qemu) {
		/* QEMU's xHCI model takes CRCR and ERSTBA when their HIGH half is written (hw/usb/hcd-xhci.c): low first */
		wr(a, (uint32_t)v);
		dsb();
		wr(a + 4, (uint32_t)(v >> 32));
		dsb();
		return;
	}
	wr(a + 4, (uint32_t)(v >> 32));
	dsb();
	wr(a, (uint32_t)v);
	dsb();
}

static void
hsync(uint32_t off, uint32_t len)
{
	uintptr_t a = ((uintptr_t)h.mem + off) & ~((uintptr_t)h.line - 1), end = (uintptr_t)h.mem + off + len;

	for (; a < end; a += h.line) {
		__asm__ volatile ("dc civac, %0" : : "r" (a) : "memory");
	}
	dsb();
}

static volatile uint32_t *
trb(uint32_t off, uint32_t i)
{
	return (volatile uint32_t *)(void *)(h.mem + off + 16 * i);
}

/* a ring of RING_TRBS, the last a link back to its start (toggle cycle) */
static void
ring_init(uint32_t off, uint32_t *idx, uint32_t *cyc)
{
	volatile uint32_t *l = trb(off, RING_TRBS - 1);

	bzero(h.mem + off, 16 * RING_TRBS);
	l[0] = (uint32_t)(h.pa + off);
	l[1] = (uint32_t)((h.pa + off) >> 32);
	l[3] = 6u << 10 | 1u << 1;
	*idx = 0;
	*cyc = 1;
	hsync(off, 16 * RING_TRBS);
}

static uint64_t
ring_put(uint32_t off, uint32_t *idx, uint32_t *cyc, uint64_t p, uint32_t st, uint32_t ctl)
{
	volatile uint32_t *t = trb(off, *idx);
	uint64_t at = h.pa + off + 16 * *idx;

	t[0] = (uint32_t)p;
	t[1] = (uint32_t)(p >> 32);
	t[2] = st;
	dsb();
	t[3] = ctl | *cyc;
	hsync(off + 16 * *idx, 16);
	if (++*idx == RING_TRBS - 1) {
		volatile uint32_t *l = trb(off, RING_TRBS - 1);

		l[3] = 6u << 10 | 1u << 1 | *cyc;
		hsync(off + 16 * (RING_TRBS - 1), 16);
		*idx = 0;
		*cyc ^= 1;
	}
	return at;
}

/* the next event, if any: 32 transfer, 33 command completion, 34 port status change (0: none) */
static uint32_t
ev_next(void)
{
	volatile uint32_t *t = trb(H_EV, h.ei);
	uint32_t type;

	hsync(H_EV + 16 * h.ei, 16);
	if ((t[3] & 1) != h.ec) {
		return 0;
	}
	h.ev_ptr = t[0] | (uint64_t)t[1] << 32;
	h.ev_res = t[2] & 0xffffff;
	h.ev_cc = t[2] >> 24;
	h.ev_slot = t[3] >> 24;
	h.ev_type = (t[3] >> 16) & 0x1f;        /* (a transfer's endpoint id) */
	type = (t[3] >> 10) & 0x3f;
	if (++h.ei == EV_TRBS) {
		h.ei = 0;
		h.ec ^= 1;
	}
	w64(RTR(0x38), (h.pa + H_EV + 16 * h.ei) | 8u);
	if (type == 34) {
		h.psc |= 1u << ((h.ev_ptr >> 24) & 31);
	}
	return type;
}

/* until an event of `want` (and, for 32 / 33, of that TRB / endpoint): its completion code, or 0x100 at the limit */
static uint32_t
ev_wait(uint32_t want, uint64_t trb_pa, uint32_t dci, uint32_t limit_ms)
{
	for (uint32_t t = 0; t <= limit_ms * 10; t++) {
		uint32_t type = ev_next();

		if (type == 0) {
			wait_us(100);
			continue;
		}
		if (type == want && (want != 33 || h.ev_ptr == trb_pa) && (want != 32 || h.ev_type == dci)) {
			return h.ev_cc;
		}
	}
	return 0x100;
}

static uint32_t
xcmd(uint64_t p, uint32_t ctl)
{
	uint64_t at = ring_put(H_CMD, &h.ci, &h.cc, p, 0, ctl);

	wr(h.db, 0);
	dsb();
	return ev_wait(33, at, 0, 300);
}

/* a control transfer on EP0 of h.slot; the data stage in H_BUF; true on success (or a short packet) */
static bool
ctrl(uint8_t type, uint8_t req, uint16_t value, uint16_t index, uint16_t len)
{
	bool in = (type & 0x80) != 0;
	uint32_t cc;

	if (len > 1024) {
		return false;
	}
	ring_put(H_EP0, &h.e0i, &h.e0c, (uint64_t)type | (uint64_t)req << 8 | (uint64_t)value << 16 | (uint64_t)index << 32 |
	    (uint64_t)len << 48, 8, 2u << 10 | 1u << 6 | (len ? (in ? 3u : 2u) : 0u) << 16);
	if (len) {
		hsync(H_BUF, len);
		ring_put(H_EP0, &h.e0i, &h.e0c, h.pa + H_BUF, len, 3u << 10 | (in ? 1u << 16 : 0));
	}
	ring_put(H_EP0, &h.e0i, &h.e0c, 0, 0, 4u << 10 | 1u << 5 | (len && in ? 0 : 1u << 16));
	wr(h.db + 4 * h.slot, 1);
	dsb();
	cc = ev_wait(32, 0, 1, 500);
	if (cc == 1 || cc == 13) {
		if (len) {
			hsync(H_BUF, len);
		}
		return true;
	}
	h.errs++;
	note("iceusbh: ep0 %02x %02x cc %u\n", type, req, cc);
	if (cc == 6 || cc == 4) {               /* stalled / transaction error: the endpoint reset, the ring moved on */
		(void)xcmd(0, 14u << 10 | 1u << 16 | h.slot << 24);
		(void)xcmd((h.pa + H_EP0 + 16 * h.e0i) | h.e0c, 16u << 10 | 1u << 16 | h.slot << 24);
	}
	return false;
}

/* ---- the eUSB2 repeater's host clock (SPMI bus 1, PPID 0x7fd), as hakios_iceland_bt.c's channel lookup ---- */
static vm_offset_t
hmap(uint64_t pa, uint32_t n)
{
	return ml_io_map_unmappable((vm_offset_t)pa, n, VM_WIMG_IO);
}

static bool
spmi_find(void)
{
	vm_offset_t core = hmap(0x0c400000u, 0x3000), map = hmap(0x0c403000u, 0x8000), own1 = hmap(0x0c43b000u, 0x8000);
	uint32_t base, cnt, o, c;
	int chosen = -1;

	h.spmi_tried = true;
	if (core == 0 || map == 0 || own1 == 0 || (rd(core) >> 28) != 8) {
		return false;
	}
	base = rd(core + 4) & 0x1fff;
	cnt = rd(core + 8) & 0x1fff;
	for (uint32_t n = base; n < base + cnt && n < 0x2000 && 4 * (n - base) < 0x8000; n++) {
		if ((rd(map + 4 * n) & 0x1fff) == PPID_REPEATER && (rd(own1 + 4 * (n - base)) & 7) == 0) {
			chosen = (int)n;
			break;
		}
	}
	if (chosen < 0) {
		note("iceusbh: repeater: no apps channel\n");
		return false;
	}
	o = 0x0c4c0000u + 0x20u * (uint32_t)chosen;
	c = 0x0c900000u + 0x200u * (uint32_t)chosen;
	h.sobsv = hmap(o & ~0xfffu, 0x1000);
	h.schnv = hmap(c & ~0xfffu, 0x1000);
	if (h.sobsv == 0 || h.schnv == 0) {
		return false;
	}
	h.sobsv += o & 0xfff;
	h.schnv += c & 0xfff;
	return true;
}

static int
spmi_rw(uint8_t reg, int val)
{
	uint32_t st = 0;
	int v = -1;

	if (!u.quiet) {
		redwood_spmi_lock();
	}
	if (val >= 0) {
		wr(h.schnv + 0x10, (uint32_t)val);
		wr(h.schnv, (uint32_t)reg << 4);
		for (int t = 0; t < 1000 && !((st = rd(h.schnv + 8)) & 1); t++) {
			wait_us(1);
		}
	}
	wr(h.sobsv, 1u << 27 | (uint32_t)reg << 4);
	for (int t = 0; t < 100 && !((st = rd(h.sobsv + 8)) & 1); t++) {
		wait_us(10);
	}
	if (st == 1) {
		v = (int)(rd(h.sobsv + 0x18) & 0xff);
	}
	if (!u.quiet) {
		redwood_spmi_unlock();
	}
	return v;
}

/*
 * USBH-D (iceusbh 0x200), sheng's way first: UniXNU sheng drivers/QcomDwc3 d4e96f32 QcomDwc3.cpp:176-203 repeater(init, host)
 * (enable, the PMIC's tuning table, then the 19.2 MHz host clock; QcomEusb2Phy.h:41-44, PM8550B's table). Our values: Fedora's
 * repeater init (9045ca65 phy-qcom-eusb2-repeater.c:147-190 eusb2_repeater_init(): EN_CTL1 =
 * RPTR_EN, the "qcom,pm8550b-eusb2-repeater" table (:91-95; pmih0108-kaanapali.dtsi:94-97), then the board's DT values over it
 * in the driver's order (kaanapali-oneplus-iceland.dts:1901-1915: preem 3, disc-thres 7, amplitude 14, slew 2, squelch
 * -2000 bp = index 4). The final values only, each read back; Fedora has the same in either role (stock's device-mode list).
 */
static const uint8_t rptr_tune[][2] = {
	{ 0x46, 0x80 }, { 0x57, 0x03 }, { 0x53, 0x07 }, { 0x51, 0x0e }, { 0x55, 0x02 }, { 0x54, 0x04 },
};

/*
 * T8 (23 Dec 2026, owner's yes relayed 23 Dec; survey/iceland-twin-2026-12-23 TWIN-REPORT.md T8, OURS-WRONG.md W36), word
 * iceusbh_t8 (code default 0, not built in; =1 on), and only with iceusbh bit 0x200 (ICEUSBH_RPTR): in the host role the eUSB2
 * repeater (PMIH0108 eusb2-repeater@fd00, build/stock/live-fdt.dtb) gets our stock tree's host list instead of its device list:
 * squelch 0x54 4 -> 5, slew 0x55 2 -> 3, pre-emphasis 0x57 3 -> 5; 0x51 0e and 0x53 07 as in both lists. The device list goes
 * back at the leave of the host role (repeater(false)) and at the loader hand-off (quiesce, test starts only); a restart, a
 * power-off or a panic with a stick in leaves the host values in the chip, and the next start resets them (usb-7, CONFIRM-2:
 * after three dock starts that had left 0x55 at 2, the next start found it at 0). Only 0x51, 0x53, 0x54, 0x55, 0x57; every
 * write read back, one line each
 * ("N differ" and which). Theirs: power/IcelandWcnPower.cpp:756-760, 836-853 (method only); the values are our stock device
 * tree's (host-param-override-seq), not theirs. Nothing else of the power chip, no charger register.
 */
static const uint8_t rptr_t8_host[][2] = {
	{ 0x51, 0x0e }, { 0x53, 0x07 }, { 0x54, 0x05 }, { 0x55, 0x03 }, { 0x57, 0x05 },
};
static const uint8_t rptr_t8_dev[][2] = {
	{ 0x51, 0x0e }, { 0x53, 0x07 }, { 0x54, 0x04 }, { 0x55, 0x02 }, { 0x57, 0x03 },
};

/* writes the table, each register read back; the line names what was found, what was written and what differs; returns how many differ */
static uint32_t
repeater_tune(const uint8_t (*tab)[2], uint32_t n, const char *name)
{
	int was[6], now[6];
	uint32_t bad = 0;
	char line[200], diff[100];
	size_t at = 0, dt = 0;

	diff[0] = 0;
	for (uint32_t i = 0; i < n && i < 6; i++) {
		was[i] = spmi_rw(tab[i][0], -1);
	}
	for (uint32_t i = 0; i < n && i < 6; i++) {
		now[i] = spmi_rw(tab[i][0], tab[i][1]);
		if (now[i] != tab[i][1]) {
			bad++;
			dt += (size_t)snprintf(diff + dt, sizeof(diff) - dt, " %02x reads %x", tab[i][0], now[i]);
			dt = dt < sizeof(diff) ? dt : sizeof(diff) - 1;
		}
		at += (size_t)snprintf(line + at, sizeof(line) - at, "%s%02x %x->%02x", i ? ", " : "", tab[i][0], was[i], tab[i][1]);
		at = at < sizeof(line) ? at : sizeof(line) - 1;
	}
	note("iceusbh: repeater tune (%s): %s; read back: %u differ%s; status %x\n", name, line, bad, diff, spmi_rw(0x08, -1));
	return bad;
}

static void
repeater(bool host)
{
	int a, b;

	if (host) {
		h.t8_label = NULL;                      /* usb-6: set below only when the T8 list was written in this entry */
	}
	if (h.qemu || (!h.spmi_tried && !(h.spmi_ok = spmi_find())) || !h.spmi_ok) {
		return;
	}
	if (host && (h.bits & ICEUSBH_RPTR)) {
		repeater_tune(rptr_tune, 6, "Fedora's");
		if (h.t8) {
			h.t8_host = true;               /* usb-8: before the first write, so whatever stops us now puts the device list back */
			h.t8_label = "T8 host list (54=05 55=03 57=05)";
			if (repeater_tune(rptr_t8_host, 5, "T8 host list, iceusbh_t8=1") != 0) {
				/* usb-6: not all taken: the device list again; the flag stays only if that also failed (the leave tries) */
				const uint32_t bad = repeater_tune(rptr_t8_dev, 5, "T8 not taken: device list");

				h.t8_host = bad != 0;
				h.t8_label = bad != 0 ? "mixed (T8 not taken, device list not all taken either)" :
				    "device list (T8 not taken)";
			}
		}
	}
	if (!host && h.t8_host) {
		if ((h.bits & ICEUSBH_RPTR) && repeater_tune(rptr_t8_dev, 5, "T8 device list again") != 0) {
			(void)repeater_tune(rptr_t8_dev, 5, "T8 device list again, second try");      /* usb-6: once more */
		}
		h.t8_host = false;                      /* usb-8: after the last write */
	}
	a = spmi_rw(0xe8, host ? 0x40 : 0);
	b = spmi_rw(0xed, host ? 0x40 : 0);
	note("iceusbh: repeater %s: %x %x\n", host ? "host" : "dev", a, b);
}

/* ---- the controller ---- */
static void xhci_stop(void);

static bool
xhci_start(void)
{
	uint32_t v, pg;

	if (h.mem == NULL) {
		vm_offset_t va = 0;

		h.line = 4u << ((__builtin_arm_rsr64("CTR_EL0") >> 16) & 0xf);
		if ((!dma_low_first() || kmem_alloc_contig(kernel_map, &va, H_BYTES, 0, 0xfffff, 0, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
		    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) && kmem_alloc_contig(kernel_map, &va, H_BYTES, 0, 0, 0,
		    KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
			return false;
		}
		h.mem = (uint8_t *)va;
		h.pa = kvtophys(va);
		if (h.pa == 0 || kvtophys(va + H_BYTES - 1) != h.pa + H_BYTES - 1) {
			return false;
		}
	}
	bzero(h.mem, H_BYTES);
	hsync(0, H_BYTES);
	v = XR(0);
	h.caplen = v & 0xff;
	h.op = h.x + h.caplen;
	h.rt = h.x + (XR(0x18) & ~0x1fu);
	h.db = h.x + (XR(0x14) & ~3u);
	h.ports = XR(4) >> 24;
	h.slots = XR(4) & 0xff;
	h.csz = (XR(0x10) & 4) ? 64 : 32;
	h.sp = ((XR(8) >> 21) & 0x1f) << 5 | XR(8) >> 27;
	pg = rd(OPR(8)) & 0xffff;
	note("iceusbh: xhci %x hcs %08x %08x hcc %08x ports %u slots %u sp %u pg %x\n", v >> 16, XR(4), XR(8), XR(0x10),
	    h.ports, h.slots, h.sp, pg);
	if (h.sp > 10 || !(pg & 1) || h.slots == 0) {
		return false;
	}
	wr(OPR(0), rd(OPR(0)) & ~1u);
	(void)wait_bits(OPR(4), 1, 1, 20000, 100);
	wr(OPR(0), 2);                                  /* HCRST */
	dsb();
	wait_us(1000);
	if (!wait_bits(OPR(0), 2, 0, 200000, 1000) || !wait_bits(OPR(4), 1u << 11, 0, 200000, 1000)) {
		note("iceusbh: hcrst %08x %08x\n", rd(OPR(0)), rd(OPR(4)));
		return false;
	}
	wr(OPR(0x38), (rd(OPR(0x38)) & ~0xffu) | 1);   /* one device slot */
	for (uint32_t i = 0; i < h.sp; i++) {
		((volatile uint64_t *)(void *)(h.mem + H_SPA))[i] = h.pa + H_SP + 0x1000u * i;
	}
	((volatile uint64_t *)(void *)(h.mem + H_DCBAA))[0] = h.sp ? h.pa + H_SPA : 0;
	*(volatile uint64_t *)(void *)(h.mem + H_ERST) = h.pa + H_EV;
	*(volatile uint32_t *)(void *)(h.mem + H_ERST + 8) = EV_TRBS;
	hsync(0, H_EV);
	ring_init(H_CMD, &h.ci, &h.cc);
	h.ei = 0;
	h.ec = 1;
	w64(OPR(0x30), h.pa + H_DCBAA);
	w64(OPR(0x18), (h.pa + H_CMD) | 1);
	wr(RTR(0x28), 1);
	w64(RTR(0x38), h.pa + H_EV);
	w64(RTR(0x30), h.pa + H_ERST);
	wr(RTR(0x20), 0);                               /* IMAN: interrupts off (polled) */
	/* the controller holds what we wrote, or it never runs (no DMA from a half-written address) */
	if ((rd(OPR(0x30)) | (uint64_t)rd(OPR(0x34)) << 32) != h.pa + H_DCBAA ||
	    (rd(RTR(0x30)) | (uint64_t)rd(RTR(0x34)) << 32) != h.pa + H_ERST) {
		note("iceusbh: readback %08x %08x\n", rd(OPR(0x30)), rd(RTR(0x30)));
		return false;
	}
	wr(OPR(0), 1);                                  /* run, no interrupts */
	if (!wait_bits(OPR(4), 1, 0, 20000, 100)) {
		note("iceusbh: no run %08x\n", rd(OPR(4)));
		xhci_stop();
		return false;
	}
	v = xcmd(0, 23u << 10);                         /* No-Op */
	note("iceusbh: run sts %08x noop cc %u\n", rd(OPR(4)), v);
	h.slot = 0;
	h.psc = ~0u;                                    /* look at every port once */
	if (v != 1) {
		xhci_stop();                            /* halted and reset: no DMA once we give up */
		return false;
	}
	return true;
}

static void
xhci_stop(void)
{
	if (h.x == 0 || h.op == 0) {
		return;
	}
	wr(OPR(0), rd(OPR(0)) & ~1u);
	(void)wait_bits(OPR(4), 1, 1, 20000, 100);
	wr(OPR(0), 2);
	dsb();
	wait_us(1000);
	(void)wait_bits(OPR(0), 2, 0, 200000, 1000);
}

#define PORTSC(p)       OPR(0x400 + 0x10 * ((p) - 1))
#define PS_KEEP         ((1u << 0) | (1u << 3) | (0xfu << 10) | (1u << 30) | (0xfu << 5) | (1u << 9) | (3u << 14) | \
	                 (7u << 25))

static void
hid_out(const char *line)
{
#if defined(XNU_TARGET_OS_OSX)
	if ((h.bits & ICEUSBH_HID) && !u.quiet) {
		iceland_hid_line(line);
	}
#else
	(void)line;
#endif
}

static void
dev_gone(void)
{
	if (h.slot != 0) {
		(void)xcmd(0, 10u << 10 | h.slot << 24);
		if (h.kind != 0) {
			hid_out("R");
		}
		note("iceusbh: port %u gone\n", h.port);
	}
	h.slot = h.port = h.dci = h.kind = 0;
}

/* the HID boot interface's interrupt endpoint: configured, its first report asked */
static bool
hid_start(uint32_t ep, uint32_t mps, uint32_t interval)
{
	volatile uint32_t *c;
	uint32_t n = 0;

	h.dci = 2 * (ep & 0xf) + 1;
	h.imps = mps > 64 ? 64 : mps;
	if (h.speed == 3) {
		n = interval ? interval - 1 : 0;
	} else {
		for (uint32_t f = interval * 8; f > 1; f >>= 1) {
			n++;
		}
		n = n < 3 ? 3 : n > 10 ? 10 : n;
	}
	ring_init(H_INT, &h.ini, &h.inc);
	bzero(h.mem + H_IN, 0x1000);
	c = (volatile uint32_t *)(void *)(h.mem + H_IN);
	c[1] = 1u | 1u << h.dci;
	c = (volatile uint32_t *)(void *)(h.mem + H_IN + h.csz);
	c[0] = h.dci << 27 | h.speed << 20;
	c[1] = h.port << 16;
	c = (volatile uint32_t *)(void *)(h.mem + H_IN + h.csz * (1 + h.dci));
	c[0] = (n & 0xff) << 16;
	c[1] = mps << 16 | 7u << 3 | 3u << 1;
	c[2] = (uint32_t)(h.pa + H_INT) | 1;
	c[3] = (uint32_t)((h.pa + H_INT) >> 32);
	c[4] = mps << 16 | mps;
	hsync(H_IN, 0x1000);
	if (xcmd(h.pa + H_IN, 12u << 10 | h.slot << 24) != 1) {
		note("iceusbh: cfg ep %x failed\n", ep);
		return false;
	}
	ring_put(H_INT, &h.ini, &h.inc, h.pa + H_REP, h.imps, 1u << 10 | 1u << 5 | 1u << 2);
	wr(h.db + 4 * h.slot, h.dci);
	return true;
}

/* a device on port p: reset, address, descriptors, and the HID boot interface when asked */
static void
dev_new(uint32_t p)
{
	volatile uint32_t *c;
	uint32_t ps, cc, total, i, ep = 0, emps = 0, ival = 0, cfgval;
	uint8_t *b = h.mem + H_BUF;

	ps = rd(PORTSC(p));
	if (!(ps & 2)) {                                /* USB2: reset to enable */
		wr(PORTSC(p), (ps & PS_KEEP) | 1u << 4);
		(void)wait_bits(PORTSC(p), 1u << 21, 1u << 21, 200000, 1000);
		ps = rd(PORTSC(p));
		wr(PORTSC(p), (ps & PS_KEEP) | 0xfeu << 16);
		wait_us(20000);
		ps = rd(PORTSC(p));
	}
	h.speed = (ps >> 10) & 0xf;
	if (!(ps & 2) || h.speed == 0) {
		note("iceusbh: port %u not enabled %08x\n", p, ps);
		return;
	}
	cc = xcmd(0, 9u << 10);
	if (cc != 1) {
		note("iceusbh: enable slot cc %u\n", cc);
		return;
	}
	h.slot = h.ev_slot;
	h.port = p;
	h.mps0 = h.speed == 4 ? 512 : h.speed == 3 ? 64 : 8;
	ring_init(H_EP0, &h.e0i, &h.e0c);
	bzero(h.mem + H_IN, 0x2000);
	((volatile uint64_t *)(void *)(h.mem + H_DCBAA))[h.slot] = h.pa + H_DEV;
	c = (volatile uint32_t *)(void *)(h.mem + H_IN);
	c[1] = 3;
	c = (volatile uint32_t *)(void *)(h.mem + H_IN + h.csz);
	c[0] = 1u << 27 | h.speed << 20;
	c[1] = p << 16;
	c = (volatile uint32_t *)(void *)(h.mem + H_IN + 2 * h.csz);
	c[1] = h.mps0 << 16 | 4u << 3 | 3u << 1;
	c[2] = (uint32_t)(h.pa + H_EP0) | 1;
	c[3] = (uint32_t)((h.pa + H_EP0) >> 32);
	c[4] = 8;
	hsync(0, 0x2000);
	hsync(H_IN, 0x2000);
	cc = xcmd(h.pa + H_IN, 11u << 10 | h.slot << 24);
	if (cc != 1) {
		note("iceusbh: address cc %u port %u speed %u\n", cc, p, h.speed);
		dev_gone();
		return;
	}
	if (!ctrl(0x80, 6, 0x100, 0, 8)) {
		dev_gone();
		return;
	}
	if (b[7] != h.mps0 && b[7] >= 8) {              /* full speed: EP0's real packet size, by Evaluate Context */
		h.mps0 = b[7];
		c = (volatile uint32_t *)(void *)(h.mem + H_IN);
		c[0] = 0;
		c[1] = 2;
		c = (volatile uint32_t *)(void *)(h.mem + H_IN + 2 * h.csz);
		c[1] = h.mps0 << 16 | 4u << 3 | 3u << 1;
		hsync(H_IN, 0x1000);
		(void)xcmd(h.pa + H_IN, 13u << 10 | h.slot << 24);
	}
	if (!ctrl(0x80, 6, 0x100, 0, 18) || !ctrl(0x80, 6, 0x200, 0, 9)) {
		dev_gone();
		return;
	}
	h.devs++;
	total = b[2] | b[3] << 8;
	cfgval = b[5];
	total = total > 1024 ? 1024 : total;
	if (!ctrl(0x80, 6, 0x200, 0, (uint16_t)total)) {
		dev_gone();
		return;
	}
	/* the device descriptor again (H_BUF now holds the configuration): its fields were logged below from a copy */
	{
		uint8_t cfg[1024];

		memcpy(cfg, b, total);
		(void)ctrl(0x80, 6, 0x100, 0, 18);
		note("iceusbh: dev port %u speed %u %04x:%04x cls %x/%x/%x mps %u cfg %u B\n", p, h.speed, b[8] | b[9] << 8,
		    b[10] | b[11] << 8, b[4], b[5], b[6], h.mps0, total);
		for (i = 0; i + 2 <= total && cfg[i] >= 2; i += cfg[i]) {
			if (cfg[i + 1] == 4 && i + 9 <= total) {
				note("iceusbh: if %u cls %x/%x/%x ep %u\n", cfg[i + 2], cfg[i + 5], cfg[i + 6], cfg[i + 7], cfg[i + 4]);
				if (h.kind == 0 && cfg[i + 5] == 3 && cfg[i + 6] == 1 && (cfg[i + 7] == 1 || cfg[i + 7] == 2)) {
					h.kind = cfg[i + 7];
					h.ifc = cfg[i + 2];
				}
			} else if (cfg[i + 1] == 5 && i + 7 <= total && h.kind != 0 && ep == 0 && (cfg[i + 2] & 0x80) &&
			    (cfg[i + 3] & 3) == 3) {
				ep = cfg[i + 2];
				emps = (cfg[i + 4] | cfg[i + 5] << 8) & 0x7ff;
				ival = cfg[i + 6];
			}
		}
	}
	if (!(h.bits & ICEUSBH_HID) || h.kind == 0 || ep == 0) {
		h.kind = 0;
		return;
	}
	if (!ctrl(0x00, 9, (uint16_t)cfgval, 0, 0) || !ctrl(0x21, 0x0b, 0, (uint16_t)h.ifc, 0)) {
		h.kind = 0;
		return;
	}
	(void)ctrl(0x21, 0x0a, 0, (uint16_t)h.ifc, 0);  /* SET_IDLE 0 (a mouse may stall it) */
	if (!hid_start(ep, emps, ival)) {
		h.kind = 0;
		return;
	}
	note("iceusbh: hid %s ep %x mps %u int %u\n", h.kind == 1 ? "kbd" : "mouse", ep, emps, ival);
	h.mx = h.my = 0x4000;
}

static void
hid_report(uint32_t len)
{
	uint8_t *r = h.mem + H_REP;
	char line[48];
	int n;

	hsync(H_REP, 64);
	h.reps++;
	if (h.kind == 1 && len >= 8 && memcmp(r, h.last, 8) != 0) {
		n = snprintf(line, sizeof(line), "K %x", r[0]);
		for (uint32_t k = 2; k < 8; k++) {
			if (r[k] > 3) {
				n += snprintf(line + n, sizeof(line) - (size_t)n, " %x", r[k]);
			}
		}
		memcpy(h.last, r, 8);
		hid_out(line);
	} else if (h.kind == 2 && len >= 3) {
		int32_t x = (int32_t)h.mx + 16 * (int8_t)r[1], y = (int32_t)h.my + 16 * (int8_t)r[2];

		h.mx = (uint32_t)(x < 0 ? 0 : x > 0x7fff ? 0x7fff : x);
		h.my = (uint32_t)(y < 0 ? 0 : y > 0x7fff ? 0x7fff : y);
		snprintf(line, sizeof(line), "A %x %x %x", r[0] & 7, h.mx, h.my);
		hid_out(line);
	}
	if (h.reps <= 3 || h.reps % 500 == 0) {
		note("iceusbh: reports %u\n", h.reps);
	}
}

/* the host role's pass: events, ports, reports */
static void
host_poll(void)
{
	uint32_t type, p;

	while ((type = ev_next()) != 0) {
		if (type == 32 && h.slot != 0 && h.ev_type == h.dci && h.kind != 0 && h.ev_slot == h.slot) {
			if (h.ev_cc == 1 || h.ev_cc == 13) {
				hid_report(h.imps - (h.ev_res < h.imps ? h.ev_res : h.imps));
			} else if (++h.errs <= 5) {
				note("iceusbh: int cc %u\n", h.ev_cc);
			}
			if (h.ev_cc == 1 || h.ev_cc == 13 || h.ev_cc == 4) {
				ring_put(H_INT, &h.ini, &h.inc, h.pa + H_REP, h.imps, 1u << 10 | 1u << 5 | 1u << 2);
				wr(h.db + 4 * h.slot, h.dci);
			}
		}
	}
	for (p = 1; p <= h.ports && h.psc != 0; p++) {
		uint32_t ps;

		if (!(h.psc & (1u << p)) && h.psc != ~0u) {
			continue;
		}
		ps = rd(PORTSC(p));
		wr(PORTSC(p), (ps & PS_KEEP) | (ps & 0xfeu << 16));
		note("iceusbh: port %u sc %08x\n", p, ps);
		if ((ps & 1) && h.slot == 0) {
			wait_us(100000);                /* debounce (USB 2.0 7.1.7.3: 100 ms) */
			dev_new(p);
		} else if (!(ps & 1) && h.port == p) {
			dev_gone();
		}
	}
	h.psc = 0;
}

static void
gadget_stop(void)
{
	set_bits(DWC(DCTL), RUN_STOP, 0);
	(void)wait_bits(DWC(DSTS), DEVCTRLHLT, DEVCTRLHLT, 100000, 100);
	wr(DWC(DEVTEN), 0);
	wr(DWC(DALEPENA), 0);
	wr(DWC(GEVNTSIZ), 1u << 31);
	if (u.line_state & 1) {
		hid_closed();
	}
	for (uint32_t p = 0; p < NPHYS; p++) {
		u.ep[p].busy = 0;
	}
	u.configured = u.address = 0;
	u.line_state = 0;
	u.phase = PH_IDLE;
	u.pend_addr = u.pend_cfg = 0;
}

static void
core_role(uint32_t prtcap)
{
	/* UH9 0x4000: into the host role no GCTL.CoreSoftReset on DWC_usb31 >= 1.90a (h.nogrst: Linux core.c:212-234; piano
	 * XhciHost.h:212-216); the way back to the device role keeps it (sheng setCoreRole's way, QcomDwc3.cpp:665-675) unless
	 * UH11 0x40000000 NOGRSTB (Linux's rule both ways; caihong setCoreRole), never at a quiesce */
	if (!(h.nogrst && (prtcap == 1 || ((h.bits & ICEUSBH_NOGRSTB) && !u.quiet)))) {
		set_bits(DWC(GCTL), 0, 1u << 11);
		wait_us(100000);
		set_bits(DWC(GCTL), 1u << 11, 0);
	} else if (prtcap != 1) {
		note("iceusbh: uh11: device role, gctl reset skipped\n");
	}
	set_bits(DWC(GCTL), 3u << 12, prtcap << 12);
	set_bits(DWC(GUSB2PHYCFG), 1u << 6 | 1u << 8, 0);
	set_bits(DWC(GUSB3PIPECTL), 1u << 17, 0);
}

/*
 * ---- USBH-D (28 Nov 2026): Fedora's host-mode steps (hakios_iceland_usbh.h 0x400 DWC3HOST, 0x800 SS) ------------------------
 * Facts (GPL-2.0, values and order only) from the owner's Fedora kernel 9045ca65 (build/wf/q92e/linux): drivers/usb/dwc3/core.c,
 * host.c, core.h; dwc3-qcom.c; drivers/phy/qualcomm/phy-qcom-qmp-combo.c with phy-qcom-qmp-{qserdes-com,qserdes-txrx,pcs,
 * pcs-usb}-v8.h and phy-qcom-qmp-dp-com-v3.h (the tables below are those headers' offsets resolved); drivers/clk/qcom/
 * gcc-kaanapali.c, tcsrcc-kaanapali.c; drivers/usb/typec/ucsi/ucsi_glink.c; arch/arm64/boot/dts/qcom/kaanapali.dtsi:4029-4075,
 * 5003-5068, kaanapali-oneplus-iceland.dts:203-246. Every access a single plain 32-bit ldr / str (rd / wr above).
 */
#define GUCTL1          0xc11c
#define GVERNUMBER      0xc1a0
#define GUCTL3          0xc60c

/*
 * 0x400: core.c:1449-1462 (snps,resume-hs-terminations), :663-708 (UX_EXIT_PX never set), :1517-1535 (DWC_usb31 1.70a-1.80a);
 * with 0x800 also :1505-1516 LLUCTL(0).FORCE_GEN1 (0xd024 b10) when the core's maximum speed is SuperSpeed (Gen 1): no
 * maximum-speed in kaanapali.dtsi, so dwc3_check_params (:1946-1966) takes it from GHWPARAMS3.SSPHY_IFC (1 = Gen 1 -> SUPER
 * on DWC_usb31, 2 = Gen 2 -> SUPER_PLUS: no FORCE_GEN1)
 */
#define LLUCTL0_PA      0x0a60d024ULL

static void
dwc3_host_bits(void)
{
	uint32_t ver = rd(DWC(GVERNUMBER)), ifc = rd(DWC(GHWPARAMS3)) & 3u, llu = 0;

	set_bits(DWC(GUCTL1), 0, 1u << 10);
	set_bits(DWC(GUSB3PIPECTL), 1u << 27, 0);
	if ((u.snpsid >> 16) == 0x3331 && ver >= 0x3137302au && ver <= 0x3138302au) {
		set_bits(DWC(GUCTL3), 0, 1u << 16);
	}
	if (h.ss && (u.snpsid >> 16) == 0x3331 && ifc == 1) {
		static vm_offset_t lpage;

		if (lpage == 0) {
			lpage = hmap(LLUCTL0_PA & ~0xfffULL, 0x1000);
		}
		if (lpage != 0) {
			set_bits(lpage + (LLUCTL0_PA & 0xfff), 0, 1u << 10);
			llu = rd(lpage + (LLUCTL0_PA & 0xfff));
		}
	}
	note("iceusbh: dwc3 host bits (Fedora's): snpsid %08x ver %08x ssphy_ifc %u; guctl1 %08x guctl3 %08x u2phy %08x u3pipe %08x "
	    "lluctl0 %08x\n", u.snpsid, ver, ifc, rd(DWC(GUCTL1)), rd(DWC(GUCTL3)), rd(DWC(GUSB2PHYCFG)), rd(DWC(GUSB3PIPECTL)), llu);
}

/* 0x800: the QMP USB3/DP combo PHY @0x88e8000 (16 KiB), v8 layout (qmp-combo.c:2735-2750) */
#define QMP_PA          0x088e8000ULL
#define GCC50_PA        0x00150000ULL           /* GCC + 0x50000: the USB3 PHY's BCRs and GDSC */
#define TLMM60_PA       (0x0f100000ULL + 0x1000ULL * 60)
#define QC_MODE         0x0000                  /* DP_COM (dp-com-v3.h): PHY_MODE_CTRL, b0 USB3, b1 DP */
#define QC_SWRST        0x0004
#define QC_PWRDN        0x0008                  /* b0 SW_PWRDN (set = powered) */
#define QC_SWI          0x000c
#define QC_TYPEC        0x0010                  /* b1 SW_PORTSELECT_MUX, b0 SW_PORTSELECT_VAL (reverse) */
#define QC_RSTOVRD      0x001c                  /* b0/b1 DP reset/mux, b2/b3 USB3, b4/b5 USB4 */
#define QM_SERDES       0x1000
#define QM_TXA          0x1400
#define QM_RXA          0x1600
#define QM_TXB          0x1800
#define QM_RXB          0x1a00
#define QM_PCS          0x1e00                  /* SW_RESET +0, STATUS1 +0x14 (b6 PHYSTATUS), PWRDN +0x40, START +0x44 */
#define QM_PCS_USB      0x2100
#define QM_AON          0x2000                  /* UH8: PCS_AON (offsets_v8 pcs_aon): +0 clamp, +0x08 USB3, +0x10 DP toggle */

/* offset, value, lanes (1 A, 2 B, 3 both): qmp-combo.c:2086-2217 sm8750_usb3_{serdes,tx,rx,pcs,pcs_usb}_tbl (kaanapali's, :3349-3360) */
static const uint16_t qmp_serdes[][2] = {
	{ 0x000, 0xc0 }, { 0x004, 0x01 }, { 0x010, 0x02 }, { 0x014, 0x16 }, { 0x018, 0x36 }, { 0x01c, 0x04 }, { 0x020, 0x16 },
	{ 0x024, 0x41 }, { 0x028, 0x41 }, { 0x02c, 0x00 }, { 0x030, 0x55 }, { 0x034, 0x75 }, { 0x038, 0x01 }, { 0x03c, 0x01 },
	{ 0x048, 0x25 }, { 0x04c, 0x02 }, { 0x050, 0x5c }, { 0x054, 0x0f }, { 0x058, 0x5c }, { 0x05c, 0x0f }, { 0x060, 0xc0 },
	{ 0x064, 0x01 }, { 0x070, 0x02 }, { 0x074, 0x16 }, { 0x078, 0x36 }, { 0x080, 0x08 }, { 0x084, 0x1a }, { 0x088, 0x41 },
	{ 0x08c, 0x00 }, { 0x090, 0x55 }, { 0x094, 0x75 }, { 0x098, 0x01 }, { 0x0a8, 0x25 }, { 0x0ac, 0x02 }, { 0x0bc, 0x0a },
	{ 0x0c0, 0x01 }, { 0x0cc, 0x62 }, { 0x0d0, 0x02 }, { 0x0e8, 0x0c }, { 0x110, 0x1a }, { 0x124, 0x14 }, { 0x140, 0x04 },
	{ 0x170, 0x20 }, { 0x174, 0x16 }, { 0x1a4, 0xb6 }, { 0x1a8, 0x4a }, { 0x1ac, 0x36 }, { 0x1b4, 0x0c },
};
static const uint16_t qmp_tx[][3] = {
	{ 0x034, 0x00, 3 }, { 0x038, 0x00, 3 }, { 0x03c, 0x1f, 3 }, { 0x040, 0x09, 3 }, { 0x084, 0xf5, 3 }, { 0x08c, 0x11, 3 },
	{ 0x090, 0x31, 3 }, { 0x094, 0x5f, 3 }, { 0x0a4, 0x12, 3 }, { 0x0e4, 0x21, 1 }, { 0x0e4, 0x05, 2 },
};
static const uint16_t qmp_rx[][2] = {
	{ 0x008, 0x0a }, { 0x014, 0x06 }, { 0x030, 0x2f }, { 0x034, 0x7f }, { 0x03c, 0xff }, { 0x040, 0x0f }, { 0x044, 0x99 },
	{ 0x04c, 0x08 }, { 0x050, 0x08 }, { 0x054, 0x00 }, { 0x058, 0x0a }, { 0x060, 0x20 }, { 0x0d4, 0x54 }, { 0x0d8, 0x0f },
	{ 0x0dc, 0x13 }, { 0x0ec, 0x0e }, { 0x0f0, 0x4a }, { 0x0f4, 0x0a }, { 0x0f8, 0x07 }, { 0x0fc, 0x00 }, { 0x110, 0x27 },
	{ 0x118, 0x0c }, { 0x11c, 0x04 }, { 0x124, 0x0e }, { 0x15c, 0x3f }, { 0x160, 0xbf }, { 0x164, 0xff }, { 0x168, 0xdf },
	{ 0x16c, 0xed }, { 0x170, 0x19 }, { 0x174, 0x09 }, { 0x178, 0x91 }, { 0x17c, 0xb7 }, { 0x180, 0xaa }, { 0x1a0, 0x04 },
	{ 0x1a4, 0x38 }, { 0x1a8, 0x0c }, { 0x1b0, 0x10 }, { 0x1e4, 0x14 }, { 0x1f8, 0x08 },
};
static const uint16_t qmp_pcs[][2] = {
	{ 0x0c4, 0xc4 }, { 0x0c8, 0x89 }, { 0x0cc, 0x20 }, { 0x0d8, 0x13 }, { 0x0dc, 0x21 }, { 0x188, 0x55 }, { 0x190, 0xe7 },
	{ 0x194, 0x03 }, { 0x1b0, 0x0a }, { 0x1c0, 0x88 }, { 0x1c4, 0x13 }, { 0x1d0, 0x0c }, { 0x1dc, 0x4b }, { 0x1ec, 0x10 },
};
static const uint16_t qmp_pcs_usb[][2] = {
	{ 0x018, 0xf8 }, { 0x03c, 0x07 }, { 0x040, 0x40 }, { 0x044, 0x00 },
};

/* GCC (gcc-kaanapali.c): USB3_PHY_GDSC 0x50018 (:3196-3206), BCRs 0x50000 phy / 0x50008 common (:3419-3424, kaanapali.dtsi
 * resets "phy", "common"), branches aux 0x39068, com_aux 0x3906c, pipe 0x39070 (:3046-3100), the pipe source mux 0x39074
 * (:329-343: 0 = the PHY's pipe clock, 2 = XO); TCSR USB3_CLKREF_EN 0x1504c (tcsrcc-kaanapali.c:36-48).
 * Sheng's way first (UniXNU sheng drivers/QcomDwc3 d4e96f32, BSD-2-Clause-Patent; SM8550, same blocks): QcomDwc3.cpp:584 the
 * PHY GDSC 0x50018, :307-334 qmpInit (BCRs 0x50000 / 0x50008 pulsed, clocks, the pipe mux to the PHY, DP_COM, the generated
 * Linux tables of QcomQmpUsb3.h = scripts/gen-qmp-usb3-table.py, PCS start, PHYSTATUS polled 200 us x 1000), :336-343
 * superSpeedInit (orientation from the TLMM orientation GPIO, active high), :216-221 selectUtmiClock and the UTMI clock when
 * the PHY is not there. Our values are kaanapali's (sm8750 tables, v8 offsets), no PS5169 retimer on this board. */
#define G5_PHY_BCR      0x000
#define G5_COM_BCR      0x008
#define G5_GDSCR        0x018
#define G5_CFG_GDSCR    0x01c
#define G_AUX           0x068
#define G_COM_AUX       0x06c
#define G_PIPE          0x070
#define G_PIPE_MUX      0x074
#define T_USB3_CLKREF   0x04c

static uint32_t
qmp_table(vm_offset_t base, const uint16_t (*t)[2], uint32_t n)
{
	uint32_t bad = 0;

	for (uint32_t i = 0; i < n; i++) {
		wr(base + t[i][0], t[i][1]);
		bad += (rd(base + t[i][0]) & 0xff) != t[i][1];
	}
	return bad;
}

static void
qmp_bits(vm_offset_t r, uint32_t clear, uint32_t set)
{
	wr(r, (rd(r) & ~clear) | set);
	(void)rd(r);                            /* qphy_setbits / clrbits: the write is through */
}

/*
 * DPX item 3: the QMP PHY shared with icedp in USB3DP mode (pin D / F, PAN mux 3). icedp's s2_phy does Linux's com_init
 * for QMPPHY_MODE_USB3DP (mode USB3 | DP, both PCS resets released) and publishes hakios_iceland_dp_usb3 = 1; ss_up then
 * runs qmp_combo_usb_power_on alone (the USB3 PCS: tables, out of reset, started, PHYSTATUS). Who goes first downs only its
 * own half: USB3 down while DP holds = its PCS only; DP down while USB3 holds = DP back in reset, the common part handed
 * over (2: DP powered it up, so the USB side's ss_down takes it down as com_exit; 3: found powered, left so). Both sides
 * take hakios_iceland_qmp_take / _give (hakios_iceland_dp.c) around their PHY steps.
 */
extern volatile uint32_t hakios_iceland_dp_usb3;
bool hakios_iceland_qmp_take(void);
void hakios_iceland_qmp_give(void);

/*
 * DPX item 4 (iceusbh_ddr=1, built in): the USB controller's DDR vote while the host role lasts, Linux dwc3-qcom's (facts
 * only, 673a9c28): usb-ddr USB_MEMORY_AVG_SS_BW 1000 MBps / USB_MEMORY_PEAK_SS_BW 2500 MBps (our DT's dwc3 has no
 * maximum-speed: Linux votes the SuperSpeed pair at any speed), held across runtime / idle suspend on kaanapali (af09c5e2,
 * a display tearing fix; 2c804d6f's smaller idle vote is opt-in, default the full vote): set at enter_host, cleared at
 * leave_host, so U3 / idle never drops it. hakios_iceland_cpu.c folds it into MC0's one APPS vote (IB max, AB this);
 * MC0 (DDR) ONLY, no SH0, no LLCC. Sheng has no USB DDR vote.
 */
#define USB_DDR_AB_KBPS 1000000u
#define USB_DDR_IB_KBPS 2500000u
extern volatile uint32_t hakios_iceland_usb_ddr_ib_kbps, hakios_iceland_usb_ddr_ab_kbps;
volatile uint32_t hakios_iceland_usb_ddr_ib_kbps, hakios_iceland_usb_ddr_ab_kbps;

/* qmp_combo_usb_power_off (:4519-4540): PCS reset, stopped, powered down; the pipe branch off (its clock is the PCS's) */
static void
ss_pcs_off(vm_offset_t q)
{
	qmp_bits(q + QM_PCS + 0x00, 0, 1);              /* PCS SW_RESET */
	qmp_bits(q + QM_PCS + 0x44, 3, 0);              /* SERDES_START | PCS_START off */
	qmp_bits(q + QM_PCS + 0x40, 1, 0);              /* power down (active low) */
}

/* the QMP USB3 PHY off as qmp_combo_usb_power_off() + qmp_combo_com_exit() (:4519-4540, :4284-4299); GDSC as it was found */
static void
ss_down(void)
{
	vm_offset_t q = h.qmp;

	if (q == 0) {
		return;
	}
	if (h.ss_shared) {
		const bool locked = hakios_iceland_qmp_take();
		const uint32_t own = hakios_iceland_dp_usb3;

		ss_pcs_off(q);
		if (own != 2 && own != 4) {
			/* DP still holds the PHY (1), or it was found powered (3): the USB3 PCS only, the common part left */
			wr(GCC(G_PIPE), rd(GCC(G_PIPE)) & ~1u);
			dsb();
			if (own == 3) {
				hakios_iceland_dp_usb3 = 0;
			}
			h.ss = h.ss_shared = false;
			if (locked) {
				hakios_iceland_qmp_give();
			}
			note("iceusbh: ss: USB3 PCS down beside DP (dp_usb3 %u): pcs %08x/%08x/%08x, the common part %s\n", own,
			    rd(q + QM_PCS), rd(q + QM_PCS + 0x40), rd(q + QM_PCS + 0x44), own == 1 ? "icedp's" : "left as found");
			return;
		}
		/* 2 / 4: DP left first and had powered the PHY up itself: com_exit here, the GDSC as DP found it (2 collapsed) */
		h.ss_gdsc_found = own == 2 ? 1u : 0u;
		hakios_iceland_dp_usb3 = 0;
		h.ss_shared = false;
		if (locked) {
			hakios_iceland_qmp_give();
		}
	} else {
		ss_pcs_off(q);
	}
	/* UH8: the PCS words for the log are read here, while the PHY is still clocked and out of reset; after the BCRs and
	 * the clocks below a QMP read would be an access to a block in reset with no clock */
	uint32_t pcs0 = rd(q + QM_PCS), pcs40 = rd(q + QM_PCS + 0x40), pcs44 = rd(q + QM_PCS + 0x44);
	wr(h.gcc5 + G5_PHY_BCR, rd(h.gcc5 + G5_PHY_BCR) | 1u);
	wr(h.gcc5 + G5_COM_BCR, rd(h.gcc5 + G5_COM_BCR) | 1u);
	dsb();
	wr(GCC(G_PIPE), rd(GCC(G_PIPE)) & ~1u);
	wr(GCC(G_COM_AUX), rd(GCC(G_COM_AUX)) & ~1u);
	wr(u.tcsr + T_USB3_CLKREF, rd(u.tcsr + T_USB3_CLKREF) & ~1u);
	wr(GCC(G_AUX), rd(GCC(G_AUX)) & ~1u);
	dsb();
	if (h.ss_gdsc_found & 1u) {
		wr(h.gcc5 + G5_GDSCR, rd(h.gcc5 + G5_GDSCR) | 1u);       /* it was collapsed when found */
		dsb();
	}
	h.ss = false;
	note("iceusbh: ss: USB3 PHY down: pcs %08x/%08x/%08x (before reset) bcr %08x %08x clocks %08x %08x %08x clkref %08x gdscr %08x\n",
	    pcs0, pcs40, pcs44, rd(h.gcc5 + G5_PHY_BCR), rd(h.gcc5 + G5_COM_BCR),
	    rd(GCC(G_AUX)), rd(GCC(G_COM_AUX)), rd(GCC(G_PIPE)), rd(u.tcsr + T_USB3_CLKREF), rd(h.gcc5 + G5_GDSCR));
}

/* the controller's PIPE clock: the UTMI clock (true) or the USB3 PHY's (false), dwc3-qcom.c:700-720 */
static void
pipe_utmi(bool utmi)
{
	set_bits(QS(QS_GENERAL), 0, 1u << 8);
	wait_us(100);
	set_bits(QS(QS_GENERAL), utmi ? 0 : (1u << 0 | 1u << 3), utmi ? (1u << 0 | 1u << 3) : 0);
	wait_us(100);
	set_bits(QS(QS_GENERAL), 1u << 8, 0);
}

static bool
branch_on(vm_offset_t r, bool halt)
{
	wr(r, rd(r) | 1u);
	dsb();
	return !halt || wait_bits(r, 1u << 31, 0, 10000, 10);
}

/*
 * The QMP USB3 PHY up, Fedora's order: the power domain (genpd), qmp_combo_com_init() (:4138-4282: resets pulsed, clocks,
 * pipe clock, DP_COM power / reset override / port select / USB3 mode / out of reset, PCS powered), qmp_combo_usb_power_on()
 * (:4432-4517: the tables, PCS out of reset, started, PHYSTATUS low within 10 ms), then the controller's PIPE clock from it.
 */
/*
 * DP4 (30 Nov 2026): the QMP PHY is shared with icedp's S2 (bsd/dev/hakios_iceland_dp.c), which powers its DP half for AUX.
 * It asks hakios_iceland_usbh_ss_held() first and refuses while the USB3 PHY is up; ss_up() refuses while DP holds it
 * (hakios_iceland_dp_phy, 0 without icedp: then nothing changes here).
 */
extern volatile uint32_t hakios_iceland_dp_phy;
extern volatile uint32_t hakios_iceland_usbh_pan_dp;   /* hakios_iceland_battery.c usbh_pan: DP alt mode on the plug (its
	                                                 * PAN mux, DPX item 3: 2 DP 4 lanes, 3 USB3 + DP; 0 none) */
int hakios_iceland_usbh_ss_held(void);

int
hakios_iceland_usbh_ss_held(void)
{
	return h.ss ? 1 : 0;
}

/* qmp_combo_usb_power_on (:4432-4517): serdes, TX and RX of both lanes, PCS, PCS_USB; PCS out of reset, started, PHYSTATUS
 * low within 10 ms; then the pipe branch reads on */
static bool
ss_power_on(vm_offset_t q, uint32_t *bad, uint32_t *waited)
{
	bool ok;

	*bad += qmp_table(q + QM_SERDES, qmp_serdes, sizeof(qmp_serdes) / sizeof(qmp_serdes[0]));
	for (uint32_t i = 0; i < sizeof(qmp_tx) / sizeof(qmp_tx[0]); i++) {
		for (uint32_t l = 0; l < 2; l++) {
			vm_offset_t r = q + (l == 0 ? QM_TXA : QM_TXB) + qmp_tx[i][0];

			if (qmp_tx[i][2] & (1u << l)) {
				wr(r, qmp_tx[i][1]);
				*bad += (rd(r) & 0xff) != qmp_tx[i][1];
			}
		}
	}
	*bad += qmp_table(q + QM_RXA, qmp_rx, sizeof(qmp_rx) / sizeof(qmp_rx[0]));
	*bad += qmp_table(q + QM_RXB, qmp_rx, sizeof(qmp_rx) / sizeof(qmp_rx[0]));
	*bad += qmp_table(q + QM_PCS, qmp_pcs, sizeof(qmp_pcs) / sizeof(qmp_pcs[0]));
	*bad += qmp_table(q + QM_PCS_USB, qmp_pcs_usb, sizeof(qmp_pcs_usb) / sizeof(qmp_pcs_usb[0]));
	qmp_bits(q + QM_PCS + 0x00, 1, 0);              /* out of reset */
	qmp_bits(q + QM_PCS + 0x44, 0, 3);              /* SERDES_START | PCS_START */
	while ((rd(q + QM_PCS + 0x14) & (1u << 6)) && *waited < 10000) {
		wait_us(200);
		*waited += 200;
	}
	ok = !(rd(q + QM_PCS + 0x14) & (1u << 6));
	/* the PIPE clock must run before the controller takes it (else its next reset times out): its branch reads on */
	return ok && wait_bits(GCC(G_PIPE), 1u << 31, 0, 1000, 10);
}

/*
 * DPX item 3 (iceusbh_ss_dp=1, built in): PAN mux 3 (pin D / F: DP on two lanes, USB3 on the other pair). Linux's order
 * (facts only, 673a9c28 qmp-combo.c typec_mux_set :5255-5310 -> reconfigure_phy :4620-4645, commits f8180b17, c4a7027a,
 * c52b0c08, 4d79e018, 4053889d): ONE com_init in QMPPHY_MODE_USB3DP (icedp's s2_phy: mode USB3 | DP, the DP and USB3 PCS
 * resets released), then usb_power_on (here: the USB3 PCS) and the DP part (icedp's AUX / S3 on its two lanes); dwc3-qcom
 * takes the PHY's pipe clock (UTMI only in DP-only modes C / E). Here: wait up to 3 s for icedp's USB3DP com_init
 * (hakios_iceland_dp_usb3 = 1), then the USB3 PCS alone. Any failure: the PCS back off, USB 2 (UTMI as PIPE) beside DP,
 * as DOCK1. Sheng has none (no DP, its QcomDwc3 qmpInit is USB3-only); piano's displayport.md (lenzhang, GPL: the
 * method only): pin D / F = USB3 + DP on two lanes under one shared DP_COM owner.
 */
static bool
ss_up_beside_dp(void)
{
	vm_offset_t q;
	uint32_t ms = 0, mux, bad = 0, waited = 0;
	bool ok, locked;

	while (!(hakios_iceland_dp_phy && hakios_iceland_dp_usb3 == 1) && ms < 3000 && hakios_iceland_usbh_pan_dp == 3) {
		delay(10000);
		ms += 10;
	}
	if (!(hakios_iceland_dp_phy && hakios_iceland_dp_usb3 == 1)) {
		note("iceusbh: ss: pin D (PAN mux %u): icedp's USB3DP com_init not there after %u ms (dp_phy %u dp_usb3 %u): USB 2 "
		    "beside DP this entry\n", hakios_iceland_usbh_pan_dp, ms, hakios_iceland_dp_phy, hakios_iceland_dp_usb3);
		return false;
	}
	if (h.qmp == 0) {
		h.qmp = hmap(QMP_PA, 0x4000);
		h.gcc5 = hmap(GCC50_PA, 0x1000);
		h.tlmm60 = hmap(TLMM60_PA, 0x1000);
	}
	q = h.qmp;
	if (q == 0 || h.gcc5 == 0) {
		note("iceusbh: ss: cannot map the PHY\n");
		return false;
	}
	locked = hakios_iceland_qmp_take();
	if (!locked || !(hakios_iceland_dp_phy && hakios_iceland_dp_usb3 == 1)) {
		if (locked) {
			hakios_iceland_qmp_give();
		}
		note("iceusbh: ss: pin D: the QMP PHY %s: USB 2 beside DP\n", locked ? "left by icedp meanwhile" : "busy 50 ms");
		return false;
	}
	mux = rd(GCC(G_PIPE_MUX)) & 3u;
	note("iceusbh: ss: pin D (+%u ms): beside icedp's USB3DP com_init: dp_com mode %08x rst %08x typec %08x pwrdn %08x; pcs "
	    "status %08x pwrdn %08x; pipe %08x (mux %u)\n", ms, rd(q + QC_MODE), rd(q + QC_RSTOVRD), rd(q + QC_TYPEC), rd(q + QC_PWRDN),
	    rd(q + QM_PCS + 0x14), rd(q + QM_PCS + 0x40), rd(GCC(G_PIPE)), mux);
	ok = (rd(q + QC_MODE) & 3u) == 3u && (rd(q + QC_RSTOVRD) & 0xcu) == 0;
	if (ok && mux != 0) {
		wr(GCC(G_PIPE_MUX), rd(GCC(G_PIPE_MUX)) & ~3u);  /* the pipe clock from the PHY (sheng QcomDwc3.cpp:316) */
		dsb();
		ok = (rd(GCC(G_PIPE_MUX)) & 3u) == 0;
	}
	if (ok) {
		(void)branch_on(GCC(G_PIPE), false);
		qmp_bits(q + QM_PCS + 0x40, 0, 1);       /* com_init's PCS SW_PWRDN (powered) */
		ok = ss_power_on(q, &bad, &waited);
	}
	note("iceusbh: ss: USB3 PCS beside DP %s (%u readback differences, %u us): pcs status %08x start %08x; pipe %08x; dp_com "
	    "mode %08x rst %08x\n", ok ? "up" : "NOT READY: back off, USB 2 beside DP", bad, waited, rd(q + QM_PCS + 0x14),
	    rd(q + QM_PCS + 0x44), rd(GCC(G_PIPE)), rd(q + QC_MODE), rd(q + QC_RSTOVRD));
	if (!ok) {
		ss_pcs_off(q);
		wr(GCC(G_PIPE), rd(GCC(G_PIPE)) & ~1u);
		dsb();
		hakios_iceland_qmp_give();
		return false;
	}
	h.ss = h.ss_shared = true;
	hakios_iceland_qmp_give();
	pipe_utmi(false);                               /* the controller's PIPE clock from the PHY now */
	return true;
}

static bool
ss_up(void)
{
	vm_offset_t q, t60;
	uint32_t v, bad = 0, rev, mux, waited = 0;
	bool ok;

	if (h.ss_dp && hakios_iceland_usbh_pan_dp == 3) {
		return ss_up_beside_dp();               /* DPX item 3 */
	}
	if (hakios_iceland_dp_phy) {
		note("iceusbh: ss: icedp (DP4) holds the QMP PHY's DP half: no USB3 PHY this entry\n");
		return false;
	}
	/*
	 * DOCK1 (8 Dec 2026, with iceusbh_dock=1): DisplayPort on the plug (the last PAN: SVID ff01, mux 2 DP or 3 USB3 + DP) ->
	 * this entry stays USB 2 (UTMI as PIPE, the QMP PHY untouched), whichever side comes first. Without it a dock's gate
	 * could open before icedp's S2 takes the PHY (the 1 s debounce is the only order), and ss_up's BCR pulses / USB3-only
	 * DP_COM would cost the picture. Method: Linux (facts only) pmic_glink_altmode.c mux 2 = DP 4 lanes, qmp-combo.c
	 * usb_power_on skips USB3 in DP-only mode and dwc3-qcom.c takes UTMI as PIPE there; piano's USB2HOST lease beside DP
	 * (lenzhang PianoUsbComboLease.h, GPL-2.0-or-later: the method only). A dock's hub, keyboard and mouse need USB 2 only.
	 */
	if (h.sinkhost && hakios_iceland_usbh_pan_dp) {
		note("iceusbh: ss: DisplayPort on the plug (PAN): USB 2 only this entry (iceusbh_dock)\n");
		return false;
	}
	if (h.qmp == 0) {
		h.qmp = hmap(QMP_PA, 0x4000);
		h.gcc5 = hmap(GCC50_PA, 0x1000);
		h.tlmm60 = hmap(TLMM60_PA, 0x1000);
	}
	q = h.qmp;
	t60 = h.tlmm60;
	if (q == 0 || h.gcc5 == 0 || t60 == 0) {
		note("iceusbh: ss: cannot map the PHY\n");
		return false;
	}
	/* the plug's orientation as Fedora takes it: pmic-glink orientation-gpios = TLMM 60, high = reverse */
	rev = rd(t60 + 4) & 1u;
	mux = rd(GCC(G_PIPE_MUX)) & 3u;
	h.ss_gdsc_found = rd(h.gcc5 + G5_GDSCR);
	note("iceusbh: ss: as found: gdscr %08x bcr %08x %08x clocks aux %08x com_aux %08x pipe %08x (mux %u) clkref %08x; "
	    "dp_com mode %08x pwrdn %08x rst %08x typec %08x; pcs status %08x; gpio60 %08x/%08x (%s)\n", h.ss_gdsc_found,
	    rd(h.gcc5 + G5_PHY_BCR), rd(h.gcc5 + G5_COM_BCR), rd(GCC(G_AUX)), rd(GCC(G_COM_AUX)), rd(GCC(G_PIPE)), mux,
	    rd(u.tcsr + T_USB3_CLKREF), rd(q + QC_MODE), rd(q + QC_PWRDN), rd(q + QC_RSTOVRD), rd(q + QC_TYPEC),
	    rd(q + QM_PCS + 0x14), rd(t60), rd(t60 + 4), rev ? "reverse" : "normal");
	if (mux != 0) {
		/* sheng QcomDwc3.cpp:316 (qmpInit): "the pipe clock comes from the PHY" -- the mux to 0, read back */
		wr(GCC(G_PIPE_MUX), rd(GCC(G_PIPE_MUX)) & ~3u);
		dsb();
		note("iceusbh: ss: pipe clock source %u -> %u (sheng's way)\n", mux, rd(GCC(G_PIPE_MUX)) & 3u);
		if (rd(GCC(G_PIPE_MUX)) & 3u) {
			return false;
		}
	}
	/* the power domain (GCC_USB3_PHY_GDSC, POLL_CFG_GDSCR) */
	v = rd(h.gcc5 + G5_GDSCR);
	if ((v & 1u) || !(v & (1u << 31))) {
		wr(h.gcc5 + G5_GDSCR, v & ~1u);
		dsb();
		if (!wait_bits(h.gcc5 + G5_CFG_GDSCR, 1u << 16, 1u << 16, 5000, 10) &&
		    !wait_bits(h.gcc5 + G5_GDSCR, 1u << 31, 1u << 31, 1000, 10)) {
			note("iceusbh: ss: the USB3 PHY GDSC does not power up (%08x %08x)\n", rd(h.gcc5 + G5_GDSCR),
			    rd(h.gcc5 + G5_CFG_GDSCR));
			return false;
		}
	}
	/* qmp_combo_com_init: resets asserted and released, then the clocks */
	wr(h.gcc5 + G5_PHY_BCR, rd(h.gcc5 + G5_PHY_BCR) | 1u);
	wr(h.gcc5 + G5_COM_BCR, rd(h.gcc5 + G5_COM_BCR) | 1u);
	dsb();
	wait_us(20);
	wr(h.gcc5 + G5_PHY_BCR, rd(h.gcc5 + G5_PHY_BCR) & ~1u);
	wr(h.gcc5 + G5_COM_BCR, rd(h.gcc5 + G5_COM_BCR) & ~1u);
	dsb();
	wait_us(20);
	ok = branch_on(GCC(G_AUX), true);
	wr(u.tcsr + T_USB3_CLKREF, rd(u.tcsr + T_USB3_CLKREF) | 1u);    /* BRANCH_HALT_DELAY */
	dsb();
	wait_us(10);
	ok = branch_on(GCC(G_COM_AUX), true) && ok;
	(void)branch_on(GCC(G_PIPE), false);            /* BRANCH_HALT_DELAY: it runs once the PHY's PLL does */
	if (!ok) {
		note("iceusbh: ss: a USB3 PHY clock stays off: aux %08x com_aux %08x\n", rd(GCC(G_AUX)), rd(GCC(G_COM_AUX)));
		ss_down();
		return false;
	}
	qmp_bits(q + QC_PWRDN, 0, 1);
	qmp_bits(q + QC_RSTOVRD, 0, 0x3f);
	wr(q + QC_TYPEC, 2u | rev);
	/* USB3 only (no DP SVID on this plug), the USB3 PHY's PCS out of reset; UH9 0x80000: USB3 + DP and the DP PHY's reset off
	 * too, as Arch's SuperSpeed stick session (03030303 / 00000000: qmp_combo_com_init's USB3DP case, qmp-combo.c:4225-4231) */
	wr(q + QC_MODE, (h.bits & ICEUSBH_DPCOM) ? 3u : 1u);
	qmp_bits(q + QC_RSTOVRD, (h.bits & ICEUSBH_DPCOM) ? 0xfu : 0xcu, 0);
	if (h.bits & ICEUSBH_DPCOM) {
		note("iceusbh: uh9: dp_com USB3+DP as Arch's stick: mode %08x rst %08x\n", rd(q + QC_MODE), rd(q + QC_RSTOVRD));
	}
	qmp_bits(q + QC_SWI, 3, 0);
	qmp_bits(q + QC_SWRST, 1, 0);
	qmp_bits(q + QM_PCS + 0x40, 0, 1);
	ok = ss_power_on(q, &bad, &waited);
	note("iceusbh: ss: USB3 PHY %s (%s, %u readback differences, %u us): pcs status %08x start %08x; pipe clock %08x; "
	    "dp_com mode %08x typec %08x rst %08x\n", ok ? "up" : "NOT READY", rev ? "reverse" : "normal", bad, waited,
	    rd(q + QM_PCS + 0x14), rd(q + QM_PCS + 0x44), rd(GCC(G_PIPE)), rd(q + QC_MODE), rd(q + QC_TYPEC),
	    rd(q + QC_RSTOVRD));
	if (h.bits & ICEUSBH_AON) {
		/* UH8 0x8000, read only: PCS_AON (0x2000 clamp, 0x2008 USB3 / 0x2010 DP toggle; pcs-aon-v8.h:10-14). Linux 9045ca65
		 * never writes them on kaanapali (qmp_v8_usb3phy_regs_layout has no AON entries, so com_init's clear :4205-4208
		 * is skipped); the owner's Arch, hosting a stick: 01010101 all three, TYPEC_CTRL 03 (reverse plug, gpio60 1) */
		note("iceusbh: ss: look: pcs_aon %08x %08x %08x status1 %08x; typec %08x mode %08x rst %08x gpio60 in %u\n",
		    rd(q + QM_AON), rd(q + QM_AON + 0x08), rd(q + QM_AON + 0x10), rd(q + QM_PCS + 0x14), rd(q + QC_TYPEC),
		    rd(q + QC_MODE), rd(q + QC_RSTOVRD), rd(t60 + 4) & 1u);
	}
	if (!ok) {
		ss_down();
		return false;
	}
	pipe_utmi(false);                               /* the controller's PIPE clock from the PHY now */
	h.ss = true;
	return true;
}

/*
 * ---- USBH-B (27 Nov 2026), iceusbh 0x80: macOS's own host stack in the host role -----------------------------------------
 * The role switch above stays lane E's (sheng setCoreRole's order); in the host role, instead of xhci_start(), stream 0x40
 * gets its identity context (hakios_iceland_usbh_smmu.h) and iokit/Native/IcelandUsbHost/IcelandXhciHost.cpp starts Apple's
 * AppleUSBXHCI (as IcelandXhciHost) on a nub of the xHCI window; on the way out the family stops it (terminate), the xHCI is
 * halted and reset whatever it left (xhci_stop), the SMMU route goes back as found, then the device role (the console).
 * The console: the port is the console's, so it goes away for the whole host role; every line meanwhile waits in the ring
 * (256 KB) and goes to the PC when the device role is back; keep_words=usbh keeps them in the loader log as well.
 */
int iceland_xhci_enter(void);
int iceland_xhci_enter_at(uint64_t pa, uint32_t size, uint32_t intid, int lo_first);    /* QEMU only */
void iceland_xhci_leave(void);
void iceland_xhci_stats(uint32_t *out);
void iceland_xhci_tree(void);
void iceland_xhci_devon(uint32_t ms);           /* UH11 */

static bool
apple_smmu(void)
{
	vm_offset_t va = 0;
	int r;

	if (h.sm.on) {
		return true;
	}
	if (h.sm.g == 0) {
		h.sm.g = hmap(SMMU_PA, USBH_SMMU_BYTES);        /* the apps SMMU, 1 MB, as the camera and the ADSP map it */
	}
	if (h.sm_table == 0) {
		if (kmem_alloc_contig(kernel_map, &va, 0x1000, 0, 0, 0, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
		    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
			va = 0;
		} else {
			usbh_smmu_table((uint64_t *)va);
			for (vm_offset_t a = va; a < va + 0x1000; a += 64) {
				__asm__ volatile ("dc cvac, %0" : : "r" (a) : "memory");
			}
			dsb();
			h.sm_table = va;
			h.sm_table_pa = kvtophys(va);
		}
	}
	if (h.sm.g == 0 || h.sm_table == 0 || h.sm_table_pa == 0) {
		note("iceusbh: apple: smmu REFUSED: no window or no table\n");
		return false;
	}
	r = usbh_smmu_plan(&h.sm);
	note("iceusbh: apple: smmu %s %d: stream 0x40 SMR %u (%08x, S2CR %08x) bank %u (CBAR %08x CBA2R %x SCTLR %08x) ASID %u "
	    "how %u, table %#llx\n", r ? "REFUSED" : "plan", r, h.sm.smr, h.sm.f_smr, h.sm.f_s2cr, h.sm.bank,
	    h.sm.f_cbar, h.sm.f_cba2r, h.sm.f_sctlr, h.sm.asid, h.sm.how, h.sm_table_pa);
	if (r != 0) {
		return false;
	}
	r = usbh_smmu_on(&h.sm, h.sm_table_pa);
	note("iceusbh: apple: smmu %s %d: bank %u SCTLR %08x TTBR0 %08x%08x; SMR %08x S2CR %08x\n", r ? "REFUSED" : "on", r,
	    h.sm.bank, rd(usbh_cb(&h.sm, h.sm.bank)), rd(usbh_cb(&h.sm, h.sm.bank) + 0x24), rd(usbh_cb(&h.sm, h.sm.bank) + 0x20),
	    rd(h.sm.g + 0x800 + 4 * h.sm.smr), rd(h.sm.g + 0xc00 + 4 * h.sm.smr));
	return r == 0;
}

/* the xHCI halted and reset before Apple's driver takes it (QEMU's bar: the firmware left it running, and AppleUSBXHCI said
 * "host controller was not halted, USBStatus 0x8" and enumerated nothing); h.op / h.ports for xhci_stop() and apple_poll() */
static void
apple_halt(void)
{
	h.op = h.x + (rd(h.x) & 0xff);
	h.ports = rd(h.x + 4) >> 24;
	xhci_stop();
	note("iceusbh: apple: xhci halted + reset: USBCMD %08x USBSTS %08x, %u ports\n", rd(h.op), rd(h.op + 4), h.ports);
}

static int
apple_enter(void)
{
	apple_halt();
	if (h.smmu_on && !apple_smmu()) {
		return -100;
	}
	return iceland_xhci_enter();
}

/*
 * UH8 at each host entry, after the role reset (hakios_iceland_usbh.h 0x1000 / 0x2000 / 0x10000; linux 9045ca65 facts only):
 * GHWPARAMS1 / PWROPT said once; the M31's HS_DISCONNECT_EN_TX set if found clear (m31 :62-63, :110-128); GCTL DSBLCLKGTNG
 * by core.c:1068-1082's rule (PWROPT not 0, not gadget-only, DWC_usb31 2.00a); the WCD9395 read skipped (no i2c3 path).
 */
static void
uh8_host(void)
{
	uint32_t hw0 = rd(DWC(GHWPARAMS0)), hw1 = rd(DWC(GHWPARAMS1)), ver = rd(DWC(GVERNUMBER)), pwropt = (hw1 >> 24) & 3u, v;

	if (!h.hw1_said) {
		h.hw1_said = true;
		note("iceusbh: dwc3: GHWPARAMS1 %08x PWROPT %u, GHWPARAMS0 %08x (mode %u), GVERNUMBER %08x, GCTL %08x\n", hw1,
		    pwropt, hw0, hw0 & 7u, ver, rd(DWC(GCTL)));
	}
	if (h.bits & ICEUSBH_M31HSD) {
		v = rd(M31(0x1bc));
		if (!(v & 0x10u)) {
			wr(M31(0x1bc), v | 0x10u);
			dsb();
		}
		note("iceusbh: m31 host: 0x1bc %08x -> %08x (HS_DISCONNECT_EN_TX %s)\n", v, rd(M31(0x1bc)),
		    (v & 0x10u) ? "was set" : "set now");
	}
	if (h.bits & ICEUSBH_CLKGT) {
		v = rd(DWC(GCTL));
		if (pwropt != 0 && (u.snpsid >> 16) == 0x3331 && ver == 0x3230302au && (hw0 & 7u) != 0) {
			set_bits(DWC(GCTL), 0, 1u);
			note("iceusbh: dwc3: DSBLCLKGTNG set (STAR 4846132, host role): gctl %08x -> %08x\n", v, rd(DWC(GCTL)));
		} else {
			note("iceusbh: dwc3: DSBLCLKGTNG not set: PWROPT %u ver %08x mode %u (the rule does not apply)\n", pwropt, ver,
			    hw0 & 7u);
		}
	}
	if ((h.bits & ICEUSBH_LOOK) && h.enters == 1) {
		note("iceusbh: wcd9395 (i2c3 0x0e): not read: this kernel has no I2C path on i2c3 (Arch USB mode: 020=09 403=98 "
		    "404=14 405=00 413=01 415=c0 419=0d; reverse plug 403=f8 404=94)\n");
	}
}

/*
 * ---- UH9 (28 Nov 2026; hakios_iceland_usbh.h 0x4000 / 0x20000 / 0x40000 / 0x100000 / 0x200000) ------------------------------
 * Into the host role, before the role reset: 0x20000 DCTL.CSFTRST with the PHYs up (Linux core.c:1376-1384 and :322-371, the
 * DWC_usb31 1.90a+ polls of 20 ms x 10; piano hostSwitch XhciHost.h:203-210 and its 50 ms after); 0x4000 decides whether
 * core_role(1) pulses GCTL.CoreSoftReset (Linux's rule, core.c:216-218: DWC_usb3, or DWC_usb31 before 1.90a = 0x3139302a).
 */
#define GVER_190A       0x3139302au

static void
uh9_reset(void)
{
	uint32_t ms = 0;

	h.nogrst = (h.bits & ICEUSBH_NOGRST) && (u.snpsid >> 16) == 0x3331 && rd(DWC(GVERNUMBER)) >= GVER_190A;
	h.drst_ms = -1;
	if (h.bits & ICEUSBH_DRST) {
		wr(DWC(DCTL), (rd(DWC(DCTL)) & ~(RUN_STOP | 0xfu << 5)) | CSFTRST);
		dsb();
		while ((rd(DWC(DCTL)) & CSFTRST) && ms < 200) {
			wait_us(20000);
			ms += 20;
		}
		wait_us(50000);
		h.drst_ms = (rd(DWC(DCTL)) & CSFTRST) ? 9999 : (int)ms;
	}
}

/* after the role reset and the host bits: 0x40000 GUCTL1 bits 31 / 24 (core.c:1464-1500); one line for 0x4000 / 0x20000 / 0x40000
 * with GSTS (CURMOD bits 1:0 = 1 host: piano hostSwitch's check, XhciHost.h:222) */
static void
uh9_host(void)
{
	uint32_t g1 = rd(DWC(GUCTL1));

	if (!(h.bits & (ICEUSBH_NOGRST | ICEUSBH_DRST | ICEUSBH_GUCTL1))) {
		return;
	}
	if (h.bits & ICEUSBH_GUCTL1) {
		set_bits(DWC(GUCTL1), 0, 1u << 31 | 1u << 24);
	}
	note("iceusbh: uh9: host: dctl reset %d ms, gctl reset %s (ver %08x), guctl1 %08x -> %08x (Arch 81001c08), gsts %08x\n",
	    h.drst_ms, h.nogrst ? "SKIPPED" : "done", rd(DWC(GVERNUMBER)), g1, rd(DWC(GUCTL1)), rd(DWC(0xc118)));
}

extern boolean_t pmap_valid_address(uint64_t pa);
extern vm_map_address_t phystokv(uint64_t pa);

/* one 32-bit word of RAM by its physical address (0: not RAM), through the kernel's own cacheable map; no cache maintenance */
static uint32_t
uh9_ram(uint64_t pa)
{
	return pa != 0 && !(pa & 3) && pmap_valid_address(pa) ? *(volatile uint32_t *)phystokv(pa) : 0;
}

/*
 * UH9 0x100000, read only, with 0x10000's 5 s line: the controller's bus-error and link words (tablet), then the xHCI's view
 * of slots 1 and 2: slot state (slot context dword 3 bits 31:27), EP0 state (dword 0 bits 2:0) and TR dequeue pointer, the
 * control / status words of the TRBs at dequeue - 2 .. + 1, and a Data Stage TRB's (type 3) buffer pointer and first 8 bytes.
 * UH10: the live slots instead of 1 and 2, more context words, dequeue - 1 .. + 2; also from uh9_trace() at a port's U3.
 */
static void
uh9_look(void)
{
	uint64_t dcbaa = rd(OPR(0x30)) | (uint64_t)rd(OPR(0x34)) << 32, dev, deq, buf;
	uint32_t csz = (rd(h.x + 0x10) & 4u) ? 64 : 32, w[8], b0, b1;
	vm_offset_t rt = h.x + (rd(h.x + 0x18) & ~0x1fu);

	if (!h.qemu) {
		if (h.ps_n == 1) {
			note("iceusbh: uh9 once: gsbuscfg %08x %08x thr %08x %08x qs08 %08x txfifo %08x %08x %08x rxfifo %08x %08x (Arch "
			    "2222000e 00007f00 0 00b00000 4 25 00258082 00a700c4 28 00288088)\n", rd(DWC(0xc100)), rd(DWC(0xc104)),
			    rd(DWC(0xc108)), rd(DWC(0xc10c)), rd(QS(QS_GENERAL)), rd(DWC(0xc300)), rd(DWC(0xc304)), rd(DWC(0xc308)),
			    rd(DWC(0xc380)), rd(DWC(0xc384)));
		}
		note("iceusbh: uh9 look: gsts %08x buserr %08x_%08x ltssm %08x\n", rd(DWC(0xc118)), rd(DWC(0xc134)), rd(DWC(0xc130)),
		    rd(DWC(0xc164)));
	}
	/* UH10: the live slots (HCSPARAMS1 MaxSlots; Apple fills every DCBAA entry at its start, so live = the slot or EP0 state
	 * not 0; its IDs grow with its retries), at most 3 a look; the slot context's dwords 0 (speed 23:20), 1 (root port 23:16)
	 * and 3 (state 31:27, address 7:0), EP0's dwords 0 (state 2:0) and 1 (CErr 2:1, type 5:3, max packet 31:16), the TRBs
	 * at dequeue - 1 .. + 2 */
	for (uint32_t s = 1, n = 0, ms = rd(h.x + 4) & 0xffu; s <= ms && n < 3; s++) {
		dev = uh9_ram(dcbaa + 8 * s) | (uint64_t)uh9_ram(dcbaa + 8 * s + 4) << 32;
		if (dev == 0 || (!(uh9_ram(dev + 12) >> 27) && !(uh9_ram(dev + csz) & 7u))) {
			continue;               /* no such slot (yet), or not in use */
		}
		n++;
		deq = (uh9_ram(dev + csz + 8) | (uint64_t)uh9_ram(dev + csz + 12) << 32) & ~0xfull;
		buf = 0;
		b0 = b1 = 0;
		for (uint32_t i = 0; i < 4; i++) {
			uint64_t t = deq + 16 * i - 16;

			w[2 * i] = uh9_ram(t + 12);
			w[2 * i + 1] = uh9_ram(t + 8);
			if (buf == 0 && ((w[2 * i] >> 10) & 0x3f) == 3) {
				buf = uh9_ram(t) | (uint64_t)uh9_ram(t + 4) << 32;
				b0 = uh9_ram(buf);
				b1 = uh9_ram(buf + 4);
			}
		}
		note("iceusbh: uh9 slot %u: mfindex %x crcr %08x; ctx %llx: slot %08x %08x %08x ep0 %08x %08x deq %llx; trb ctl/sts "
		    "%08x %08x %08x %08x %08x %08x %08x %08x; data %llx: %08x %08x\n", s, rd(rt), rd(OPR(0x18)), dev, uh9_ram(dev),
		    uh9_ram(dev + 4), uh9_ram(dev + 12), uh9_ram(dev + csz), uh9_ram(dev + csz + 4), deq, w[0], w[1], w[2], w[3], w[4],
		    w[5], w[6], w[7], buf, b0, b1);
	}
}

/* UH9 0x200000, read only: each root port's PORTSC change, the first 30 s of a host entry, at most 64 lines an entry */
static void
uh9_trace(void)
{
	uint64_t ms;

	if (!(h.bits & ICEUSBH_TRACE) || h.op == 0 || h.since == 0 || h.tr_n >= 64) {
		return;
	}
	ms = (now_us() - h.since) / 1000;
	for (uint32_t p = 1; p <= h.ports && p <= 8 && ms <= 30000; p++) {
		uint32_t v = rd(PORTSC(p)), was = h.tr_ps[p - 1];

		if (v != was) {
			note("iceusbh: uh9 ps +%llu ms %u: %08x -> %08x usbsts %08x\n", ms, p, was, v, rd(OPR(4)));
			h.tr_ps[p - 1] = v;
			h.tr_n++;
			/* UH10: an enabled port that has just entered U3: the live slots at once (0x100000) */
			if ((h.bits & ICEUSBH_BUSLK) && (v & 2u) && ((v >> 5) & 0xfu) == 3 && ((was >> 5) & 0xfu) != 3) {
				uh9_look();
			}
		}
	}
}

/*
 * UH10 0x4000000 RESUME, a diagnostic and a new kind of write (hakios_iceland_usbh.h): an enabled root port in U3 within
 * 3000 ms of the host entry or of its last reset goes back to U0 as Linux takes a port out of suspend (9045ca65 xhci-hub.c
 * xhci_set_link_state :794-805, xhci_port_state_to_neutral :444-448 = this file's PS_KEEP; USB 2: Resume, 40 ms, U0
 * :1546-1572; USB 3: U0 :1412-1428), then EP0 of the live slot on that port is rung (Linux's xhci_ring_device, :1572).
 * Every pass of the USB thread (4 ms), at most 32 an entry.
 */
static void
uh10_resume(void)
{
	uint64_t now = now_us(), dcbaa;
	uint32_t ps, ps0, csz;

	if (!(h.bits & ICEUSBH_RESUME) || !h.apple_in || h.op == 0 || h.since == 0) {
		return;
	}
	for (uint32_t p = 1; p <= h.ports && p <= 8 && h.u3_n < 32; p++) {
		ps = rd(PORTSC(p));
		if (ps & (1u << 4)) {
			h.pr_at[p - 1] = now;           /* in reset */
			continue;
		}
		if ((ps & 3u) != 3u || ((ps >> 5) & 0xfu) != 3 ||
		    now - (h.pr_at[p - 1] > h.since ? h.pr_at[p - 1] : h.since) > (uint64_t)h.u3ms * 1000) {
			continue;
		}
		bool usb2 = ((ps >> 10) & 0xfu) < 4;
		uint32_t s = 0;

		ps0 = ps;
		wr(PORTSC(p), (ps & PS_KEEP & ~(0xfu << 5)) | 1u << 16 | (usb2 ? 15u : 0u) << 5);
		if (usb2) {
			wait_us(40000);
			ps = rd(PORTSC(p));
			wr(PORTSC(p), (ps & PS_KEEP & ~(0xfu << 5)) | 1u << 16);
		}
		/* the live slot on this root port (slot context dword 1 bits 23:16), EP0 rung (target 1) */
		dcbaa = rd(OPR(0x30)) | (uint64_t)rd(OPR(0x34)) << 32;
		csz = (rd(h.x + 0x10) & 4u) ? 64 : 32;
		for (uint32_t i = 1, ms = rd(h.x + 4) & 0xffu; i <= ms && s == 0; i++) {
			uint64_t dev = uh9_ram(dcbaa + 8 * i) | (uint64_t)uh9_ram(dcbaa + 8 * i + 4) << 32;

			if (dev != 0 && (uh9_ram(dev + 12) >> 27) != 0 && ((uh9_ram(dev + 4) >> 16) & 0xffu) == p &&
			    (uh9_ram(dev + csz) & 7u) == 1) {
				s = i;
			}
		}
		if (s != 0) {
			wr(h.x + (rd(h.x + 0x14) & ~3u) + 4 * s, 1);
		}
		h.u3_n++;
		note("iceusbh: uh10: port %u in U3 (%08x) +%llu ms: resumed (%s), now %08x; EP0 of slot %u rung\n", p, ps0,
		    (now - h.since) / 1000, usb2 ? "USB 2: Resume 40 ms, U0" : "USB 3: U0", rd(PORTSC(p)), s);
	}
}

/* UH11 0x10000000 DEVON / PMLOOK's +150 ms look (IcelandXhciHost.cpp iceland_xhci_devon decides from the ms): every pass */
static void
uh11_pass(void)
{
	if (h.apple_in && h.since != 0) {
		iceland_xhci_devon((uint32_t)((now_us() - h.since) / 1000));
	}
}

/* UH9 0x400000: every CPU idle is WFI while the host role lasts (osfmk/arm64/hakios_cpu_idle.c; Linux's 2 us CPU latency request,
 * dwc3-qcom.c:60-70, :186-205) */
extern int hakios_iceland_idle_hold(int on);

static void
uh9_idle(int on)
{
	if (h.bits & ICEUSBH_IDLE) {
		note("iceusbh: uh9: cpu idle %s (core retention was %s)\n", on ? "WFI only while hosting (Linux's 2 us latency)" :
		    "released", hakios_iceland_idle_hold(on) ? "on" : "off");
	}
}

static void
uh9_say(void)
{
	note("iceusbh: UH9: no gctl reset %u, dctl reset %u, guctl1 %u, dp_com usb3+dp %u, bus look %u, portsc trace %u, idle wfi %u\n",
	    !!(h.bits & ICEUSBH_NOGRST), !!(h.bits & ICEUSBH_DRST), !!(h.bits & ICEUSBH_GUCTL1), !!(h.bits & ICEUSBH_DPCOM),
	    !!(h.bits & ICEUSBH_BUSLK), !!(h.bits & ICEUSBH_TRACE), !!(h.bits & ICEUSBH_IDLE));
	/* UH10: the bits are read where they act (IcelandXhciHost.cpp, IOServicePM.cpp); said here once */
	if (h.bits & ICEUSBH_UH10) {
		note("iceusbh: UH10: apple write look %u, U3 not passed %u, pm look %u, resume %u (%u ms), port floor %u%s\n",
		    !!(h.bits & ICEUSBH_WLOOK), !!(h.bits & ICEUSBH_NOU3), !!(h.bits & ICEUSBH_PMLOOK), !!(h.bits & ICEUSBH_RESUME),
		    h.u3ms, !!(h.bits & ICEUSBH_PORTON), (h.bits & ICEUSBH_APPLE) ? "" : " (inert: no 0x80)");
	}
	if (h.bits & ICEUSBH_UH11) {
		note("iceusbh: UH11: devon %u, u3 susphy off %u, no gctl reset back %u\n", !!(h.bits & ICEUSBH_DEVON),
		    !!(h.bits & ICEUSBH_U3SPHY), !!(h.bits & ICEUSBH_NOGRSTB));
	}
}

/* UH8 0x10000, read only: every root port's PORTSC every 5 s in the host role (PORTSC reads have no side effect) */
static void
uh8_portsc(void)
{
	char line[160];
	uint32_t n, p;
	uint64_t now;

	if (!(h.bits & ICEUSBH_LOOK) || h.op == 0 || h.ports == 0) {
		return;
	}
	now = now_us();
	if (h.ps_at != 0 && now - h.ps_at < 5000000) {
		return;
	}
	h.ps_at = now;
	n = (uint32_t)snprintf(line, sizeof(line), "#%u", ++h.ps_n);
	for (p = 1; p <= h.ports && p <= 8 && n < sizeof(line); p++) {
		n += (uint32_t)snprintf(line + n, sizeof(line) - n, " %u=%08x", p, rd(PORTSC(p)));
	}
	if (h.qemu) {
		note("iceusbh: portsc %s usbsts %08x\n", line, rd(OPR(4)));
		if (h.bits & ICEUSBH_BUSLK) {
			uh9_look();                     /* UH9 0x100000: its xHCI part */
		}
		return;
	}
	/* + the M31's speed-dependent status bytes 0x20 / 0x2c / 0x30 / 0x38 and QSCRATCH 0x58 (Arch: FS keyboard 0e - 5a 20,
	 * 002c100c; SS stick 03 - 00 00, 0028100c; its FS keyboard's root port 01 PORTSC 00000603) */
	note("iceusbh: portsc %s usbsts %08x gctl %08x m31 1bc %08x st %08x %08x %08x %08x qs58 %08x\n", line, rd(OPR(4)),
	    rd(DWC(GCTL)), rd(M31(0x1bc)), rd(M31(0x20)), rd(M31(0x2c)), rd(M31(0x30)), rd(M31(0x38)), rd(QS(0x858)));
	if (h.ps_n == 1) {
		/* once per boot, the first look of the host role: the core registers the owner's Arch (9045ca65, hosting a USB 3
		 * stick) was read with, its values beside ours (runs/usbh/arch-regdump/...-152053/side-by-side.txt) */
		if (h.llu == 0) {
			h.llu = hmap(LLUCTL0_PA & ~0xfffULL, 0x1000);
		}
		note("iceusbh: look: guctl %08x guctl1 %08x guctl2 %08x gfladj %08x u3pipe %08x lluctl0 %08x gctl %08x "
		    "(Arch: 0d014802 81001c08 0 8c80c8a0 030e1002 008b8000 00101005)\n", rd(DWC(0xc12c)), rd(DWC(GUCTL1)),
		    rd(DWC(0xc19c)), rd(DWC(0xc630)), rd(DWC(GUSB3PIPECTL)), h.llu ? rd(h.llu + (LLUCTL0_PA & 0xfff)) : 0,
		    rd(DWC(GCTL)));
	}
	if (h.bits & ICEUSBH_BUSLK) {
		uh9_look();                             /* UH9 0x100000 */
	}
}

/*
 * T8's numbers (23 Dec 2026, always, whatever iceusbh_t8 says): the root ports' error signs over a host entry, so "not worse"
 * is a number. Reads only (PORTSC / PORTLI reads have no side effect). Apple's stack owns the event ring and clears the change
 * bits after about 0.1 s, so (usb-1, CONFIRM-2) every pass of the USB thread looks (role_check, beside uh9_trace; 4 ms, 20 ms
 * with Apple's stack) and a bit counts only when it goes from 0 to 1 against that port's last PORTSC: disconnects (a connected
 * port found unconnected), connect / enable / over-current / reset / link-state / config-error changes, ports going into reset.
 * The replayed tablet traces (cdock3, 5, 6 twice, 7) keep these bits up 89 to 102 ms: 2 of 2 resets found in each. Still a
 * lower bound for bursts shorter than a pass. The USB3 ports' link error count (PORTLI 15:0) is the controller's own counter,
 * but it starts again from 0 at a port reset (usb-3), so it is added up per look and port: the rise since the last look, or the
 * new value when it is smaller (counted again from 0). Never a wrapped number; a lower bound if a reset and new errors fall
 * between two looks.
 * Babble and CRC errors (completion codes 3 and 4) are in the event ring that only Apple's stack reads: not visible here. USBSTS
 * HSE (host system error) counts when it goes 0 -> 1.
 */
static void
host_err_look(void)
{
	uint32_t sts;

	if (!h.he_on || h.op == 0 || h.ports == 0) {
		return;
	}
	h.he_looks++;
	for (uint32_t p = 1; p <= h.ports && p <= 16; p++) {
		const uint32_t ps = rd(h.op + 0x400 + 0x10 * (p - 1)), was = h.he_ps[p - 1], up = ps & ~was;
		const uint32_t li = rd(h.op + 0x400 + 0x10 * (p - 1) + 8) & 0xffff, li_was = h.he_li[p - 1];

		h.he_disc += (was & 1) && !(ps & 1);
		h.he_csc += (up >> 17) & 1;
		h.he_pec += (up >> 18) & 1;
		h.he_occ += (up >> 20) & 1;
		h.he_prc += (up >> 21) & 1;
		h.he_plc += (up >> 22) & 1;
		h.he_cec += (up >> 23) & 1;
		h.he_pr += (up >> 4) & 1;
		h.he_ps[p - 1] = ps;
		if (h.he_looks > 1) {
			h.he_lerr += li >= li_was ? li - li_was : li;   /* smaller: the port counts from 0 again after a reset */
		} else {
			h.he_lerr0 += li;                       /* the first look: the count the host entry found */
		}
		h.he_li[p - 1] = li;
	}
	sts = rd(h.op + 4);
	h.he_hse += (sts >> 2) & 1 & ~(h.he_sts >> 2);
	h.he_sts = sts;
}

static void
host_err_line(bool start, const char *why)
{
	if (start) {
		h.he_looks = h.he_disc = h.he_csc = h.he_pec = h.he_occ = h.he_prc = h.he_plc = h.he_cec = h.he_pr = h.he_hse = 0;
		bzero(h.he_ps, sizeof(h.he_ps));
		bzero(h.he_li, sizeof(h.he_li));
		h.he_sts = 0;
		h.he_lerr0 = h.he_lerr = 0;
		h.he_on = true;
		host_err_look();                        /* the first look: a bit already up at the start counts; the link counts found */
		note("iceusbh: host errors at the start (#%u): %u ports, USB3 link error count %u, USBSTS %08x; repeater %s\n", h.enters,
		    h.ports, h.he_lerr0, h.op != 0 ? rd(h.op + 4) : 0, !(h.bits & ICEUSBH_RPTR) ? "untouched (iceusbh 0x200 off)" :
		    h.t8 && h.t8_label != NULL ? h.t8_label : "device list (54=04 55=02 57=03)");
		return;
	}
	host_err_look();
	h.he_on = false;
	note("iceusbh: host errors at the end (#%u, %s, %u looks, 0 -> 1 changes): disconnects %u, port resets %u (in reset %u), connect changes %u, "
	    "enable changes %u, over-current %u, link-state changes %u, config errors %u, USB3 link errors +%u, HSE %u; babble / CRC: "
	    "not visible (Apple's event ring); repeater %s\n", h.enters, why, h.he_looks, h.he_disc, h.he_prc, h.he_pr, h.he_csc,
	    h.he_pec, h.he_occ, h.he_plc, h.he_cec, h.he_lerr, h.he_hse,
	    (h.bits & ICEUSBH_RPTR) && h.t8 && h.t8_label != NULL ? h.t8_label : "device list");
}

/* every 5 s in the host role: what macOS's stack has (only said when it changes) and an SMMU fault */
static void
apple_poll(void)
{
	uint64_t now = now_us();
	uint32_t fsr;

	if (!h.apple_in || now - h.st_at < 5000000) {
		return;
	}
	h.st_at = now;
	iceland_xhci_stats(h.st);
	/* the root ports as the controller has them (reads only: PORTSC reads have no side effect) */
	for (uint32_t p = 1, c = 0, e = 0; p <= h.ports && p <= 16; p++) {
		uint32_t ps = rd(h.op + 0x400 + 0x10 * (p - 1));

		c += ps & 1;
		e += (ps >> 1) & 1;
		h.st[4] = c | e << 8;
	}
	/* said when it changes, and every 30 s of the first 5 minutes (the interrupt path's counts with it) */
	if (h.st[1] != h.said_st[1] || h.st[2] != h.said_st[2] || h.st[3] != h.said_st[3] || h.st[4] != h.said_st[4] ||
	    h.st[5] != h.said_st[5] || h.st[6] != h.said_st[6] || (++h.st_n % 6 == 0 && now - h.since < 300000000)) {
		vm_offset_t rt = h.x + (rd(h.x + 0x18) & ~0x1fu);

		/* USBH-C: + interrupter 1 (Apple's I/O events): its IMAN / ERDP, our calls of its handler, the polls */
		note("iceusbh: apple: %u USB devices (last %04x:%04x; %u HID, %u storage), power %u, %u irqs (en %u dis %u masked %u), "
		    "ports %u in %u on, USBSTS %08x IMAN %08x ERDP %08x; io %u calls %u polls IMAN1 %08x ERDP1 %08x, %llu s\n", h.st[2],
		    h.st[3] >> 16, h.st[3] & 0xffff, h.st[5], h.st[6], h.st[1], h.st[0], h.st[7], h.st[8], h.st[9], h.st[4] & 0xff,
		    h.st[4] >> 8, rd(h.op + 4), rd(rt + 0x20), rd(rt + 0x38), h.st[10], h.st[11], rd(rt + 0x40), rd(rt + 0x58),
		    (now - h.since) / 1000000);
		memcpy(h.said_st, h.st, sizeof(h.st));
	}
	if (h.st_n == 6 || h.st_n == 24) {
		iceland_xhci_tree();            /* at 30 s and 120 s in the host role: the ports Apple's driver made */
	}
	if ((fsr = usbh_smmu_fsr(&h.sm)) != 0) {
		note("iceusbh: apple: smmu FAULT bank %u FSR %08x FAR %08x_%08x FSYNR0 %08x\n", h.sm.bank, fsr,
		    rd(usbh_cb(&h.sm, h.sm.bank) + 0x64), rd(usbh_cb(&h.sm, h.sm.bank) + 0x60), rd(usbh_cb(&h.sm, h.sm.bank) + 0x68));
		wr(usbh_cb(&h.sm, h.sm.bank) + 0x58, rd(usbh_cb(&h.sm, h.sm.bank) + 0x58));
	}
}

/*
 * ---- USB1 (01 Dec 2026; IRQ-PLAN P5): the USB thread's wait follows the link, and the core's interrupt ends it --------------
 * iceusb_tiers=1  piano's adaptive wait (UniXNU-piano 5ba8df86 package/PianoDwc3/UsbIdle.h: UsbTier, usbTier, periodMs,
 *                 kPolledPeriods 1 / 20 / 50 / 250 ms, kBusyHoldMs 200, kQuietMs 3000, linkAsleep; the USB thread's pass in
 *                 PianoDwc3.cpp :2408-2440; SPDX-License-Identifier: BSD-2-Clause-Patent, Copyright the UniXNU-piano authors;
 *                 ported with attribution, rewritten in this file's C). Per pass: busy (an event, bytes moved to the bulk IN or a
 *                 kick within 200 ms, EP0 in a data / status stage, a monitor command, or the ring holding bytes with the bulk
 *                 IN free) 1 ms; port open (configured, DTR on) 20 ms; configured 50 ms; no host (DSTS.USBLNKST 3 suspend /
 *                 4 disconnected / 5 early suspend, or not configured with no event for 3 s) 250 ms. In the host role (lane E)
 *                 the pass is 20 ms instead of 4 with Apple's stack and none of UH9 / UH10 / UH11's per-pass looks (TRACE,
 *                 RESUME, DEVON, PMLOOK), whose 4 ms stays. Without the word the old wait stays exactly (1 ms after a pass that
 *                 saw events or left bytes in the ring, else 4; 4 in the host role).
 * iceusb_irq=1    the device role's event interrupt, dwc_usb3 SPI 133 = INTID 165 (kaanapali.dtsi:5020-5031, level high),
 *                 through iceirq (osfmk/arm64/iceirq.h, API 1) as client "iceusb": piano's piano-usb-irq (PianoDwc3.cpp
 *                 :2004-2025 coreInterrupt, UsbIdle.h dwc3IrqAction): when GEVNTCOUNT holds events and GEVNTSIZ.INTMASK is
 *                 clear the handler sets INTMASK (the level line drops) and the waiter is kicked; the thread takes the events
 *                 and clears INTMASK just before it waits (events that came meanwhile raise the line at once). The waits then
 *                 only bound the bookkeeping: piano's kIrqPeriods 10 / 20 / 200 / 1000 ms (the word takes the tiers even
 *                 without iceusb_tiers=1). A wait that timed out with events pending and INTMASK clear feeds iceirq's miss
 *                 guard; after a storm or a dead line the thread sets INTMASK and uses the polled tiers for the boot (said
 *                 once). Refused (said, polled tiers for the boot) when DEV_IMOD (0xca00) is not 0 -- interrupt moderation
 *                 would need GEVNTCOUNT.EHB written after each unmask (Linux gadget.c :2987-2992, :4700-4703, facts only), a
 *                 write this lane does not make -- or when GEVNTSIZ does not read back as core_init left it (INTMASK | 4 KiB).
 *                 The first unmask is read back too: anything but the 4 KiB size alone sets INTMASK again and gives up.
 *                 One line, two roles (caihong PadUsbDwc3.cpp:525-567 routes INTID 165 to the active role's nub; sheng /
 *                 elden latch the attach, EldenUsbXhciDevice.cpp:238-256, as IcelandXhciHost does): here the device role gives
 *                 the line back (iceirq_detach, thread context) before the role switch, IcelandXhciHost gives it back at its
 *                 leave (gic_v3_spi_detach, with this word) and the device role takes it again after core_init(): never both.
 * Hardware written: DWC3 GEVNTSIZ (INTMASK, bit 31, with the size core_init programs: a register core_init / gadget_stop write
 * already; set again by gadget_stop, core_init and the quiesce: undone) and the GIC attach of INTID 165 (iceirq's, as every
 * attach). No QSCRATCH,
 * PHY, clock, GDSC or PD access here (piano's hazard: a QSCRATCH VBUS write with the clocks off reset its SoC); the handler
 * touches nothing unless the core reads powered.
 * Lines: one at the start; every 60 s "iceusb: tiers <uptime> s: <n> s: passes busy .. open .. configured .. no-host .., host
 * ..; waits irq .. kick .. timeout ..; mode ..."; iceirq's own minute line "iceirq: iceusb: ...".
 */
#include "../../osfmk/arm64/iceirq.h"

#define DEV_IMOD0       0xca00                  /* DWC3_DEV_IMOD(0) */
#define USB1_INTID      165u                    /* dwc_usb3, SPI 133 */
#define USB1_BUSY_MS    200u                    /* piano kBusyHoldMs */
#define USB1_QUIET_MS   3000u                   /* piano kQuietMs */
enum { U1_BUSY, U1_OPEN, U1_CONF, U1_IDLE };
static const uint16_t usb1_polled[4] = { 1, 20, 50, 250 };      /* piano kPolledPeriods */
static const uint16_t usb1_irqms[4] = { 10, 20, 200, 1000 };    /* piano kIrqPeriods */

static struct {
	bool on, want, off, kicked;             /* iceusb_tiers, iceusb_irq, the interrupt given up for the boot */
	bool checked;                           /* the first unmask read back */
	iceirq_t *irq;                          /* the device role's client of INTID 165 (NULL: polled) */
	uint32_t taken;                         /* handler entries that set INTMASK (piano gIrqTaken) */
	uint32_t imod, attaches;
	uint64_t act, ev, said;                 /* ms: the last activity, the last event, the last line */
	uint32_t pass[4], host, w_irq, w_kick, w_to;
} t1;

/* interrupt context, CPU0, before the EOI (iceirq.h's rules): piano's dwc3IrqAction, then INTMASK set */
static bool
usb1_irq(__unused void *ctx)
{
	uint32_t size, count;

	if (u.dwc == 0 || !u.powered) {
		return false;
	}
	size = rd(DWC(GEVNTSIZ));
	count = rd(DWC(GEVNTCOUNT));
	if ((count & 0xfffc) == 0 || (size & (1u << 31))) {
		return false;                           /* piano's stray: nothing of ours to deassert (the storm guard counts it) */
	}
	wr(DWC(GEVNTSIZ), size | 1u << 31);
	dsb();
	os_atomic_inc(&t1.taken, release);
	return true;
}

/* the device role takes INTID 165 (thread context; the core initialised, GEVNTSIZ masked as core_init leaves it) */
static void
usb1_attach(const char *why)
{
	if (!t1.want || t1.off || t1.irq != NULL || h.in_host || !u.powered || u.dwc == 0) {
		return;
	}
	t1.imod = rd(DWC(DEV_IMOD0));
	t1.attaches++;
	if (t1.imod != 0 || rd(DWC(GEVNTSIZ)) != (1u << 31 | EV_BYTES)) {
		t1.off = true;
		note("iceusb: iceusb_irq=1: REFUSED (%s, #%u): DEV_IMOD %08x, GEVNTSIZ %08x (want 0 and %08x): polled tiers\n", why,
		    t1.attaches, t1.imod, rd(DWC(GEVNTSIZ)), 1u << 31 | EV_BYTES);
		return;
	}
	t1.irq = iceirq_attach("iceusb", USB1_INTID, ICEIRQ_LEVEL, usb1_irq, NULL);
	note("iceusb: iceusb_irq=1: the core's interrupt (SPI 133, INTID 165) %s (%s, #%u); DEV_IMOD %08x\n",
	    t1.irq != NULL ? "attached: events end the wait" : "NOT attached: polled", why, t1.attaches, t1.imod);
	if (t1.irq == NULL) {
		t1.off = true;
	}
}

/* ... and gives it back before the host role takes the port (thread context; no handler of it runs after this) */
static void
usb1_detach(const char *why)
{
	if (t1.irq == NULL) {
		return;
	}
	if (u.powered && u.dwc != 0) {
		wr(DWC(GEVNTSIZ), rd(DWC(GEVNTSIZ)) | 1u << 31);
		dsb();
	}
	iceirq_detach(t1.irq);
	t1.irq = NULL;
	note("iceusb: irq: INTID 165 given back (%s)\n", why);
}

/* the minute line (both roles) */
static void
usb1_say(uint64_t now)
{
	if (t1.said == 0) {
		t1.said = now;
		return;
	}
	if (now - t1.said < 60000) {
		return;
	}
	icequiet_stat(note, "iceusb: tiers %llu s: %llu s: passes busy %u open %u configured %u no-host %u, host %u; waits irq %u kick %u timeout %u; "
	    "mode %s\n", now / 1000, (now - t1.said) / 1000, t1.pass[U1_BUSY], t1.pass[U1_OPEN], t1.pass[U1_CONF], t1.pass[U1_IDLE],
	    t1.host, t1.w_irq, t1.w_kick, t1.w_to, t1.irq != NULL && !iceirq_polling(t1.irq) ? "irq" : t1.want ? "polled (irq off)" :
	    "polled");
	bzero(t1.pass, sizeof(t1.pass));
	t1.host = t1.w_irq = t1.w_kick = t1.w_to = 0;
	t1.said = now;
}

/* the host role's pass period (the USB thread there only looks at the role, Apple's counts and the UH diagnostics) */
static uint32_t
usb1_host_ms(void)
{
	if (!t1.on && !t1.want) {
		return 4;
	}
	t1.host++;
	usb1_say(now_us() / 1000);
	return !h.apple || (h.bits & (ICEUSBH_TRACE | ICEUSBH_RESUME | ICEUSBH_DEVON | ICEUSBH_PMLOOK)) ? 4 : 20;
}

/* the device role's wait after a pass (piano's tier, then the polled sleep or the interrupt's wait) */
static void
usb1_wait(uint32_t events, uint32_t moved)
{
	uint64_t now = now_us() / 1000;
	uint32_t tier, ms, link, taken;
	bool live, woke;

	if (events != 0) {
		t1.ev = now;
	}
	if (events != 0 || moved != 0 || t1.kicked) {
		t1.act = now;
	}
	t1.kicked = false;
	link = (rd(DWC(DSTS)) >> 18) & 0xfu;
	if (u.phase == PH_DATA || u.phase == PH_WAIT_STATUS || u.phase == PH_STATUS || now - t1.act < USB1_BUSY_MS ||
	    u.mon_cmd != 0 || (u.configured && ring_used() != 0 && !u.ep[P_IN].busy)) {
		tier = U1_BUSY;
	} else if (link == 3 || link == 4 || link == 5 || (!u.configured && now - t1.ev >= USB1_QUIET_MS)) {
		tier = U1_IDLE;
	} else if (u.configured && (u.line_state & 1)) {
		tier = U1_OPEN;
	} else {
		tier = U1_CONF;
	}
	t1.pass[tier]++;
	usb1_say(now);
	live = t1.irq != NULL && !iceirq_polling(t1.irq);
	if (t1.irq != NULL && !live && !t1.off) {
		t1.off = true;                          /* piano irqOff: INTMASK set, polled from now on (no attach again) */
		wr(DWC(GEVNTSIZ), rd(DWC(GEVNTSIZ)) | 1u << 31);
		dsb();
		note("iceusb: irq: off (iceirq fell back to polling: a storm, or no interrupt with events pending): the polled tiers "
		    "from now on\n");
	}
	ms = live ? usb1_irqms[tier] : usb1_polled[tier];
	if (!live) {
		(void)iceirq_wait(NULL, ms, ms >= 20 ? ms / 8 : 0);
		t1.w_to++;
		return;
	}
	wr(DWC(GEVNTSIZ), EV_BYTES);                    /* INTMASK clear: events already there raise the line at once */
	dsb();
	if (!t1.checked) {
		uint32_t v = rd(DWC(GEVNTSIZ));         /* (bit 31 may be the handler's already) */

		t1.checked = true;
		if ((v & ~(1u << 31)) != EV_BYTES) {
			usb1_detach("REFUSED: the unmask read back wrong");    /* INTMASK set again, the line given back */
			t1.off = true;
			note("iceusb: iceusb_irq=1: REFUSED: GEVNTSIZ read back %08x after the unmask (want %08x): polled tiers\n", v,
			    EV_BYTES);
			(void)iceirq_wait(NULL, usb1_polled[tier], 0);
			t1.w_to++;
			return;
		}
	}
	taken = os_atomic_load(&t1.taken, acquire);
	woke = iceirq_wait(t1.irq, ms, ms >= 20 ? ms / 8 : 0);
	if (os_atomic_load(&t1.taken, acquire) != taken) {
		t1.w_irq++;
	} else if (woke) {
		t1.w_kick++;
		t1.kicked = true;
	} else {
		t1.w_to++;
		iceirq_note_pending(t1.irq, (rd(DWC(GEVNTCOUNT)) & 0xfffc) != 0 && !(rd(DWC(GEVNTSIZ)) & (1u << 31)));
	}
}

/* UP-usbdr: one line when a counter changed, at most 48 lines a boot (iceusb_drswap=1 only) */
static void
dr_say(const char *why)
{
	uint32_t sum = h.dr_swaps + h.dr_restarts * 3 + h.dr_refused * 7 + h.dr_clears * 11 + h.dr_spins * 13;

	if (!h.drswap || sum == h.dr_said || h.dr_lines >= 48) {
		return;
	}
	h.dr_said = sum;
	h.dr_lines++;
	note("iceusbh: drswap (%s): role swaps seen %u, host restarts allowed after a swap %u, refused host starts %u, debounce clears "
	    "%u, port-thread loops without sleep %u (gen %u)\n", why, h.dr_swaps, h.dr_restarts, h.dr_refused, h.dr_clears,
	    h.dr_spins, h.cable_gen);
}

/* UP-usbdr: a host start was refused: the gate's debounce clock is cleared at once (no stale deadline for the thread to chase) */
static void
dr_refuse(uint64_t at_us)
{
	h.dr_refused++;
	h.gate.wanted = 0;
	h.gate.since_ms = at_us / 1000;
	h.dr_clears++;
	dr_say("host start refused");
}

static void
enter_host(const char *why)
{
	int r;

	if (h.drswap && h.dr_away && h.dr_gen == h.cable_gen) {
		h.dr_restarts++;                        /* same connection, the partner is a UFP again: no replug needed */
		h.dr_away = false;
		dr_say("host again after a swap");
	}
	usb1_detach("the host role takes the port");   /* USB1: INTID 165 is the xHCI's while the host role lasts */
	h.enters++;
	note("iceusbh: host in (%s) #%u\n", why, h.enters);
	if (h.apple) {
		note("iceusbh: apple: THE USB CONSOLE GOES AWAY NOW (host role, %s); back %s; lines wait in the ring\n", why,
		    h.forced ? "after iceusbh_back s" : "on unplug");
	}
	uh9_idle(1);                                    /* UH9 0x400000 */
	if (h.ddr && !h.qemu) {
		hakios_iceland_usb_ddr_ab_kbps = USB_DDR_AB_KBPS;       /* DPX item 4: before the IB (cpu.c reads IB first) */
		hakios_iceland_usb_ddr_ib_kbps = USB_DDR_IB_KBPS;
		note("iceusbh: ddr: host role: MC0 vote AB %u / IB %u kB/s (iceusbh_ddr, the governor sends it)\n", USB_DDR_AB_KBPS,
		    USB_DDR_IB_KBPS);
	}
	gadget_stop();
	if ((h.bits & ICEUSBH_SS) && !h.qemu) {
		(void)ss_up();                          /* USBH-D: Fedora's USB3 PHY before the core's role reset; else USB 2 only */
	}
	if (!h.qemu) {
		uh9_reset();                            /* UH9 0x20000 / 0x4000 (nothing without them) */
	}
	core_role(1);
	if ((h.bits & ICEUSBH_DWC3) && !h.qemu) {
		dwc3_host_bits();                       /* USBH-D */
	}
	if (!h.qemu) {
		uh8_host();                             /* UH8: said once; 0x1000 / 0x2000 / 0x10000 when set */
		uh9_host();                             /* UH9 0x40000, and the line of 0x4000 / 0x20000 / 0x40000 */
	}
	h.ps_at = 0;
	h.tr_n = 0;                                     /* UH9 0x200000: this entry's trace from the ports as they read 0 */
	bzero(h.tr_ps, sizeof(h.tr_ps));
	h.u3_n = 0;                                     /* UH10 0x4000000 */
	bzero(h.pr_at, sizeof(h.pr_at));
	set_bits(QS(QS_HS_PHY), 1u << 20 | 1u << 28, 0);
	set_bits(QS(QS_SS_PHY), 1u << 24, 0);
	repeater(true);
	if (h.x == 0) {
		h.x = hmap(XHCI_PA, 0x8000);
	}
	h.in_host = true;
	h.since = now_us();
	if (h.apple) {
		r = h.x != 0 ? apple_enter() : -99;
		h.apple_in = r == 0;
		h.st_at = 0;
		bzero(h.said_st, sizeof(h.said_st));
		if (r == 0 && h.ss && (h.bits & ICEUSBH_DWC3)) {
			/* USBH-D: dwc3_xhci_plat_start() -> dwc3_enable_susphy(true) (host.c:65-77): the USB3 PHY may suspend now;
			 * USB 2's stays off (snps,dis_u2_susphy_quirk). UH11 0x20000000: stays off too (sheng's and caihong's way) */
			if (h.bits & ICEUSBH_U3SPHY) {
				note("iceusbh: uh11: u3 susphy kept off\n");
			} else {
				set_bits(DWC(GUSB3PIPECTL), 0, 1u << 17);
			}
		}
		note("iceusbh: apple: AppleUSBXHCI %s (%d)%s\n", r == 0 ? "started" : "NOT started", r,
		    h.ss ? " with the USB3 PHY" : "");
		host_err_line(true, NULL);              /* T8's numbers: the start */
		if (r != 0) {
			h.apple_fails++;
			iceusbh_gate_failed(&h.gate, h.cable_gen);
			h.since = 0;                    /* leave at the next look; not again on this plug */
			if (h.drswap) {
				dr_refuse(now_us());
			}
		}
		return;
	}
	if (h.x != 0 && xhci_start()) {
		host_err_line(true, NULL);              /* T8's numbers: the start */
	} else {
		note("iceusbh: host failed\n");
		h.since = 0;                            /* leave at the next look */
		if (h.drswap) {
			iceusbh_gate_failed(&h.gate, h.cable_gen);      /* the cable rule does not retry on this plug */
			dr_refuse(now_us());
		}
	}
}

static void
leave_host(const char *why)
{
	uint64_t was = h.since;

	h.leaves++;
	host_err_line(false, why);                      /* T8's numbers: the end (before the controller stops) */
	if (h.apple) {
		if (h.apple_in) {
			iceland_xhci_stats(h.st);
			iceland_xhci_leave();           /* the family stops its devices and the controller */
			h.apple_in = false;
		}
		xhci_stop();                            /* halted and reset, whatever was left: no DMA after this */
		if (h.sm.on) {
			uint32_t fsr = usbh_smmu_fsr(&h.sm);

			usbh_smmu_off(&h.sm);
			note("iceusbh: apple: smmu off (bank %u, FSR %08x), route as found\n", h.sm.bank, fsr);
		}
	} else {
		dev_gone();
		xhci_stop();
	}
	repeater(false);
	core_role(2);
	if (h.ss) {
		pipe_utmi(true);                        /* USBH-D: the UTMI clock again before the PHY goes (core_init keeps it) */
		ss_down();
	}
	h.in_host = false;
	h.left = h.unconf = now_us();
	u.ev_pos = 0;
	if (core_init()) {
		u.state = S_RUN;
		usb1_attach("the device role again");  /* USB1: IcelandXhciHost gave INTID 165 back at its leave */
	}
	uh9_idle(0);                                   /* UH9 0x400000: the cores' idle as before */
	if (hakios_iceland_usb_ddr_ib_kbps != 0) {
		hakios_iceland_usb_ddr_ib_kbps = 0;     /* DPX item 4: the host role's DDR vote off (the governor's next tick) */
		hakios_iceland_usb_ddr_ab_kbps = 0;
		note("iceusbh: ddr: host role over: USB's MC0 vote dropped\n");
	}
	if (h.apple) {
		note("iceusbh: host out (%s) after %llu s: %u USB devices (last %04x:%04x), %u irqs; console back\n", why, was ? (h.left - was) / 1000000 : 0, h.st[2], h.st[3] >> 16, h.st[3] & 0xffff, h.st[0]);
		return;
	}
	note("iceusbh: host out (%s): devs %u reps %u errs %u\n", why, h.devs, h.reps, h.errs);
}

/* USBH-B with OTG: piano's host gate on UCSI (hakios_iceland_usbh.h iceusbh_gate_*) */
static void
apple_role(int cable, uint64_t now)
{
	int src = os_atomic_load(&h.source, acquire), fresh = cable >= 0, connected = fresh && src >= 0, open, go;
	uint32_t said;

	if (h.ucsi_rule) {
		/* U1-usb (iceusb_ucsi): only a fresh status ends a session or gives the recovery budget back */
		if (fresh) {
			if (h.stale_at != 0) {
				note("iceusbh: ucsi: fresh again after %llu ms\n", (now - h.stale_at) / 1000);
				h.stale_at = 0;
			}
			if (!connected && (h.in_host || h.gate.failed_gen != 0)) {
				note("iceusbh: ucsi: fresh detach: session ends, recovery budget back\n");
			}
		} else {
			if (h.stale_at == 0) {
				h.stale_at = now ? now : 1;
				if (h.in_host) {
					note("iceusbh: ucsi: status not fresh, the host session stands (at most %u ms)\n", ICEUSB_UCSI_STALE_MS);
				}
			}
			if (h.in_host && h.since != 0 && iceusbh_ucsi_hold(1, 0, 1, (now - h.stale_at) / 1000)) {
				apple_poll();
				return;
			}
			if (!h.in_host) {
				return;                 /* nothing to end; the gate and its budget are left as they were */
			}
		}
	}
	open = iceusbh_gate_open(fresh, connected, h.partner, src, h.sinkhost);
	if (h.drswap && fresh) {
		if (!connected || h.cable_gen != h.dr_gen) {
			h.dr_away = false;              /* an unplug / a new connection: nothing carries over */
			h.dr_gen = h.cable_gen;
		} else if (h.dr_open && !open) {
			h.dr_swaps++;                   /* same connection, the partner is no UFP now: a data-role swap away */
			h.dr_away = true;
			dr_say("role swap seen");
		}
		h.dr_open = connected && open;
	}
	{
		uint32_t budget = h.gate.failed_gen;

		go = iceusbh_gate_step(&h.gate, open, connected, h.cable_gen, h.in_host, now / 1000, 1000);
		if (h.ucsi_rule && !fresh) {
			h.gate.failed_gen = budget;     /* a stale snapshot never gives the recovery budget back */
		}
	}
	said = (uint32_t)open | (uint32_t)connected << 1 | (uint32_t)(src & 3) << 2 | (uint32_t)(h.partner & 7) << 4 | 1u << 8;
	if (said != h.said_gate) {
		note("iceusbh: gate %s: UCSI %s, cable %s, partner %d, %s (gen %u)\n", open ? "OPEN" : "closed",
		    fresh ? "fresh" : "none", connected ? "in" : "out", h.partner,
		    src == 1 ? "we source" : src == 0 ? "we sink" : "power ?", h.cable_gen);
		h.said_gate = said;
	}
	if (h.in_host && h.since == 0) {
		leave_host("failed");
	} else if (go > 0) {
		enter_host("cable");
	} else if (go < 0) {
		leave_host("cable");
	} else if (h.in_host) {
		apple_poll();
	}
}

/* every pass of the USB thread: which role */
static void
role_check(void)
{
	uint64_t now = now_us();
	int cable = os_atomic_load(&h.cable, acquire), go;
	bool otg = (h.bits & ICEUSBH_OTG) != 0;

	if (h.in_host) {
		host_err_look();                        /* T8's numbers, every pass (usb-1; read only) */
		uh8_portsc();                           /* UH8 0x10000 (read only) */
		uh9_trace();                            /* UH9 0x200000 (read only) */
		uh10_resume();                          /* UH10 0x4000000 (a diagnostic write) */
		uh11_pass();                            /* UH11 0x10000000 / 0x2000000 */
	}
	if (!h.in_host && u.configured) {
		h.unconf = now;
	}
	if (h.at_s != 0 && !h.forced && !h.in_host && now - u.run_at >= (uint64_t)h.at_s * 1000000) {
		/* iceusbh_at=S (sheng's usb-host=<s>): once, S s after the device start, whatever holds the console; back after
		 * iceusbh_back s by the time rule (the unattended host-role test; no VBUS is ever made by this) */
		h.forced = true;
		enter_host("forced");
		return;
	}
	if (h.forced && h.in_host) {
		otg = false;
	}
	if (h.apple && otg) {
		apple_role(cable, now);
		return;
	}
	go = iceusbh_role(h.in_host, otg, cable, h.partner, h.in_host && h.since == 0, (unsigned)((now - u.run_at) / 1000000),
	    (unsigned)((now - h.unconf) / 1000000), (unsigned)((now - h.left) / 1000000),
	    h.in_host && h.since ? (unsigned)((now - h.since) / 1000000) : 0, h.back_s);
	if (h.drswap && otg) {
		/* UP-usbdr: iceusbh_role has no memory of a refused start (cable == 1 asks again at once); this plug's start is not repeated */
		if (h.source < 0) {
			h.gate.failed_gen = 0;          /* the cable is out: the budget is back */
		}
		if (go > 0 && h.gate.failed_gen != 0 && h.gate.failed_gen == h.cable_gen + 1) {
			go = 0;
		}
	}
	if (go > 0) {
		enter_host(otg ? "cable" : "time");
	} else if (go < 0) {
		leave_host(h.since == 0 ? "failed" : otg ? "cable" : "time");
	} else if (h.in_host && h.apple) {
		apple_poll();
	} else if (h.in_host) {
		host_poll();
	}
}

/* QEMU (iceusbh 0x40, refused on the tablet): the same host code on qemu-xhci, found by its class in the PCI ECAM */
static void
qemu_thread(__unused void *arg, __unused wait_result_t wr_)
{
	vm_offset_t ecam = 0;
	uint64_t bar = 0;
	uint32_t slot = 0;

	for (uint32_t d = 0; d < 32 && bar == 0; d++) {
		vm_offset_t f = hmap(0x4010000000ULL + ((uint64_t)d << 15), 0x1000);

		if (f == 0 || (rd(f) & 0xffff) == 0xffff || (rd(f + 8) >> 8) != 0x0c0330) {
			continue;
		}
		ecam = f;
		slot = d;
		bar = (rd(f + 0x10) & ~0xfu) | (uint64_t)((rd(f + 0x10) & 6) == 4 ? rd(f + 0x14) : 0) << 32;
		if (bar == 0) {                         /* not assigned by the firmware: the start of the 32-bit window */
			wr(f + 0x10, 0x10000000u);
			wr(f + 0x14, 0);
			bar = 0x10000000u;
		}
		wr(f + 4, rd(f + 4) | 6);               /* memory space, bus master */
		note("iceusbh: qemu xhci 00:%02x bar %llx\n", d, bar);
	}
	if (ecam != 0 && (h.bits & ICEUSBH_APPLE)) {
		/*
		 * USBH-B in QEMU (iceusbh 0x40 + 0x80; 0x40 is refused on a Qualcomm CPU): macOS's own stack on qemu-xhci, the path
		 * the tablet takes, minus the role switch and the SMMU: the nub at BAR0 (16 KB), its INTx as the line (QEMU virt's
		 * PCIe map: SPI 3 + (slot + pin) % 4, INTA, level), 64-bit registers low half first (QEMU's model latches on the high
		 * half), after 90 s (IOKit and the kexts up). Every 5 s what macOS's stack has.
		 */
		int r;
		uint64_t at;
		uint32_t qback = 0;

		/* USBH-C: iceusbh_qback=S (QEMU only) takes the stack down S s after the start, the tablet's way out (terminate,
		 * then the xHCI halted and reset): the leave path with root ports and devices, before a tablet meets it */
		PE_parse_boot_argn("iceusbh_qback", &qback, sizeof(qback));
		delay_for_interval(90, NSEC_PER_SEC);
		if ((h.x = hmap(bar, 0x4000)) == 0) {
			thread_terminate(current_thread());
		}
		apple_halt();
		uh9_idle(1);                            /* UH9 0x400000 (no retention in QEMU: logged, changes nothing) */
		r = iceland_xhci_enter_at(bar, 0x4000, 32 + 3 + slot % 4, 1);
		note("iceusbh: apple: qemu: AppleUSBXHCI %s (%d) on 00:%02x, INTID %u\n", r == 0 ? "started" : "NOT started", r, slot, 32 + 3 + slot % 4);
		h.apple_in = r == 0;
		h.since = at = now_us();
		while (h.apple_in) {
			apple_poll();
			uh8_portsc();                   /* UH8 0x10000 */
			uh9_trace();                    /* UH9 0x200000 */
			uh10_resume();                  /* UH10 0x4000000 */
			uh11_pass();                    /* UH11 0x10000000 / 0x2000000 */
			/* UH10: with the trace or the resume every 4 ms for 31 s, as the tablet's USB thread (apple_poll /
			 * uh8_portsc keep their own 5 s); else once a second. UH11: DEVON too */
			delay_for_interval((h.bits & (ICEUSBH_TRACE | ICEUSBH_RESUME | ICEUSBH_DEVON)) && now_us() - at < 31000000 ? 4 : 1000,
			    NSEC_PER_MSEC);
			if (qback != 0 && now_us() - at > (uint64_t)qback * 1000000) {
				uint64_t t0 = now_us();

				iceland_xhci_stats(h.st);
				iceland_xhci_leave();
				h.apple_in = false;
				xhci_stop();
				uh9_idle(0);
				note("iceusbh: apple: qemu: host stack out after %u s (terminate + halt %llu ms): %u USB devices before; "
				    "USBCMD %08x USBSTS %08x\n", qback, (now_us() - t0) / 1000, h.st[2], rd(h.op), rd(h.op + 4));
				break;
			}
			if (now_us() - at > 1800ull * 1000000) {
				break;
			}
		}
		thread_terminate(current_thread());
	}
	if (ecam == 0 || (h.x = hmap(bar, 0x4000)) == 0 || !xhci_start()) {
		note("iceusbh: qemu: no xhci\n");
		thread_terminate(current_thread());
	}
	h.in_host = true;
	for (;;) {
		host_poll();
		uh8_portsc();                           /* UH8 0x10000 */
		delay_for_interval(4, NSEC_PER_MSEC);
	}
}

/* ---- the USB thread ------------------------------------------------------------------------------------------------ */
static void
usb_thread(__unused void *arg, __unused wait_result_t wr_)
{
	bool up;

	os_atomic_store(&in_op, 1, release);
	up = bring_up();
	if (up) {
		u.state = S_RUN;
		note("iceusb: running: waiting for a host (1209:0001, CDC-ACM)\n");
		ikdp_start();                   /* K2 D7: icekdp_usb=1 only */
		if (t1.on || t1.want) {
			/* USB1: piano's tiers (and the interrupt): said once */
			t1.act = t1.ev = now_us() / 1000;
			note("iceusb: iceusb_tiers=%u iceusb_irq=%u: the wait follows the link (piano UsbIdle.h): busy %u, port open %u, "
			    "configured %u, no host %u ms polled; %u / %u / %u / %u ms with the interrupt; host role %u ms\n", t1.on, t1.want,
			    usb1_polled[U1_BUSY], usb1_polled[U1_OPEN], usb1_polled[U1_CONF], usb1_polled[U1_IDLE], usb1_irqms[U1_BUSY],
			    usb1_irqms[U1_OPEN], usb1_irqms[U1_CONF], usb1_irqms[U1_IDLE],
			    !h.apple || (h.bits & (ICEUSBH_TRACE | ICEUSBH_RESUME | ICEUSBH_DEVON | ICEUSBH_PMLOOK)) ? 4 : 20);
			usb1_attach("the device role");
		}
	}
	os_atomic_store(&in_op, 0, release);
	if (!up) {
		if (u.state == S_UP) {
			u.state = S_FAIL;
		}
		if (ring != NULL) {
			loader_log_tap_install(NULL);   /* nobody will read the ring: the log goes on without the tap */
			note("iceusb: no console (%u B were taken for it)\n", ring_used());
		}
		thread_terminate(current_thread());
		/* NOTREACHED */
	}
	while (u.state == S_RUN) {
		uint32_t n, moved;

		os_atomic_store(&in_op, 1, release);
		if (u.state != S_RUN) {
			os_atomic_store(&in_op, 0, release);
			break;
		}
		if (h.drswap) {
			/* UP-usbdr spin guard: a pass that begins under 50 us after the last one began slept nowhere */
			uint64_t t_us = now_us();

			if (h.dr_loop_us != 0 && t_us - h.dr_loop_us < 50) {
				h.dr_spins++;
				dr_say("thread loop without sleep");
			}
			h.dr_loop_us = t_us;
		}
		if (h.bits & ICEUSBH_HOST) {
			role_check();           /* lane E (iceusbh 0x04): may take the port into the host role and back */
		}
		if (h.in_host) {
			os_atomic_store(&in_op, 0, release);
			delay_for_interval(usb1_host_ms(), NSEC_PER_MSEC);     /* 4 ms; USB1: 20 with Apple's stack, no UH looks */
			continue;
		}
		n = poll_events();
		tick();
		moved = pump();
		os_atomic_store(&in_op, 0, release);
		if (u.mon_cmd != 0) {
			uint8_t c = u.mon_cmd;

			u.mon_cmd = 0;
			if (c == 1) {
				status_line();
			} else if (c == 4 && ikdp_on) {
				/* K2 D7: the debugger, by the owner's line; KDP polls this console until lldb continues */
				note("iceusb: kdp: entering the debugger (PC: kdp-usb-bridge.py, lldb kdp-remote 127.0.0.1)\n");
				Debugger("iceusb: kdp");
				note("iceusb: kdp: back: frames out %u (lost %u), in %u (bad %u), calls refused %u\n", ikdp_tx, ikdp_tx_lost,
				    ikdp_rx, ikdp_rx_bad, ikdp_refused);
			} else {
				note("iceusb: commands: usb (the link's state), help; !<line>: a keyboard command (icehid=1)\n");
			}
		}
		if (t1.on || t1.want) {
			usb1_wait(n, moved);    /* USB1: piano's tiers, the interrupt's wait with iceusb_irq=1 */
		} else {
			delay_for_interval(n != 0 || ring_used() != 0 ? 1 : 4, NSEC_PER_MSEC);
		}
	}
	thread_terminate(current_thread());
}

/*
 * ---- icedrop: a file from macOS to the PC over the console (/dev/icedrop; w4-audio round 6) -----------------------------
 * For a run with nobody at the tablet: a program writes a file (a recording of some megabytes) into /dev/icedrop and
 * closes it; the kernel then sends it as text lines through the USB console's ring, where the PC's console reader
 * already listens, with a SHA-256 over the bytes:
 *   icedrop: BEGIN <id> bytes=<n> lines=<n> raw=144 sha256=<64 hex> pass=<p>/<passes>
 *   icedrop: <id> <line number, 5 digits or more, from 0> <base64 of up to 144 bytes>
 *   icedrop: END <id> pass=<p>/<passes>
 * (build/runs/w4-audio/tools/icedrop_decode.py puts the file together again from the reader's console.raw or
 * console.txt, takes any line from either pass, and checks the SHA-256.) The lines go to the ring ALONE
 * (loader_log_tap_write): not into the loader log, the kept lines or the message buffer, whose few hundred KB hold the
 * run's own lines. The sender waits for room in the ring before each line (the console's own lines keep 16 KB), so
 * nothing of the file is dropped there; a line that finds no room for 5 s is given up and counted, and the whole file
 * goes twice for a reader that was away. What the log gets: one line when the file is
 * closed (bytes, SHA-256) and one when it has been sent (lines, passes, time, waits, lines given up).
 * The node is made with icedrop=1 or icerec=1 on the line. icedrop=2 (QEMU, where there is no USB console): the same
 * lines through printf instead, into the serial log. Without a console and without icedrop=2 nothing is sent; the
 * close line still gives the checksum. One file at a time (EBUSY while one is open or being sent), at most 8 MB.
 */
#include <kern/kalloc.h>
#include <kern/locks.h>
#include <libkern/crypto/sha2.h>
#include <miscfs/devfs/devfs.h>
#include <sys/conf.h>
#include <sys/errno.h>
#include <sys/proc.h>
#include <sys/uio.h>

extern bool loader_log_tap_write(const char *text, uint32_t len);       /* osfmk/arm64/loader_return.c */
void hakios_iceland_drop_init(void);

#define DROP_MAX        (8u * 1024u * 1024u)
#define DROP_RAW        144u                    /* bytes a line: 192 characters of base64 */
#define DROP_KEEP       (16u * 1024u)           /* ring room left to the console's own lines */

static LCK_GRP_DECLARE(drop_lck_grp, "icedrop");
static LCK_MTX_DECLARE(drop_lock, &drop_lck_grp);
static uint8_t *drop_buf;
static uint32_t drop_len, drop_mode, drop_passes = 2, drop_id;
static bool drop_is_open, drop_busy, drop_over;
static uint32_t drop_waits, drop_given_up;

static uint32_t
drop_b64(const uint8_t *in, uint32_t n, char *out)
{
	static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	uint32_t o = 0;

	for (uint32_t i = 0; i < n; i += 3) {
		uint32_t left = n - i, v = (uint32_t)in[i] << 16 | (left > 1 ? (uint32_t)in[i + 1] << 8 : 0) |
		    (left > 2 ? (uint32_t)in[i + 2] : 0);

		out[o++] = t[v >> 18];
		out[o++] = t[(v >> 12) & 63];
		out[o++] = left > 1 ? t[(v >> 6) & 63] : '=';
		out[o++] = left > 2 ? t[v & 63] : '=';
	}
	return o;
}

/* true while a host has the console configured and the ring is the tap's */
static bool
drop_usb_ready(void)
{
	return ring != NULL && u.state == S_RUN && u.configured != 0;
}

/* one whole line to the ring (waiting for room) or, icedrop=2, to printf */
static bool
drop_line(const char *line, uint32_t len, bool usb)
{
	if (!usb) {
		printf("%s", line);
		return true;
	}
	for (uint32_t waited = 0; RING_BYTES - ring_used() < len + DROP_KEEP || !drop_usb_ready(); waited += 2) {
		if (waited >= 5000) {
			drop_given_up++;
			return false;
		}
		if (waited == 0) {
			drop_waits++;
		}
		delay_for_interval(2, NSEC_PER_MSEC);
	}
	return loader_log_tap_write(line, len);
}

static void
drop_send(__unused void *parameter, __unused wait_result_t result)
{
	static const char hex[] = "0123456789abcdef";
	uint8_t digest[SHA256_DIGEST_LENGTH];
	char sum[2 * SHA256_DIGEST_LENGTH + 1], line[320];
	SHA256_CTX ctx;
	uint32_t len = drop_len, lines = (len + DROP_RAW - 1) / DROP_RAW, id = drop_id, n;
	uint64_t t0 = now_us(), drops0 = ring_drops;
	bool usb;

	SHA256_Init(&ctx);
	SHA256_Update(&ctx, drop_buf, len);
	SHA256_Final(digest, &ctx);
	for (uint32_t i = 0; i < SHA256_DIGEST_LENGTH; i++) {
		sum[2 * i] = hex[digest[i] >> 4];
		sum[2 * i + 1] = hex[digest[i] & 15];
	}
	sum[2 * SHA256_DIGEST_LENGTH] = 0;
	/* a host may still be on its way back (the reader re-opens the port): up to 20 s for it */
	for (uint32_t i = 0; drop_mode != 2 && ring != NULL && !drop_usb_ready() && i < 200; i++) {
		delay_for_interval(100, NSEC_PER_MSEC);
	}
	usb = drop_mode != 2 && drop_usb_ready();
	printf("icedrop: file %u closed: %u bytes%s, sha256 %s: %s\n", id, len, drop_over ? " (CUT at 8 MB)" : "", sum,
	    usb ? "going out over iceusb" : drop_mode == 2 ? "going out through printf (icedrop=2)" :
	    "NOT SENT (no USB console with a host; icedrop=2 would print it)");
	drop_waits = drop_given_up = 0;
	for (uint32_t pass = 1; (usb || drop_mode == 2) && pass <= drop_passes && drop_given_up < 4; pass++) {
		n = (uint32_t)snprintf(line, sizeof(line), "\nicedrop: BEGIN %u bytes=%u lines=%u raw=%u sha256=%s pass=%u/%u\n",
		    id, len, lines, DROP_RAW, sum, pass, drop_passes);
		(void)drop_line(line, n, usb);
		for (uint32_t k = 0; k < lines; k++) {
			uint32_t at = k * DROP_RAW, take = len - at < DROP_RAW ? len - at : DROP_RAW;

			n = (uint32_t)snprintf(line, sizeof(line), "icedrop: %u %05u ", id, k);
			n += drop_b64(drop_buf + at, take, line + n);
			line[n++] = '\n';
			line[n] = 0;
			if (!drop_line(line, n, usb) && drop_given_up >= 4) {
				break;                          /* nobody reads: 20 s were enough */
			}
			if (!usb && (k & 15) == 15) {
				/*
				 * icedrop=2 is read out of the message buffer by a poller (QEMU: runs/integ/tools/ringpoll-big.py, a
				 * snapshot of the 1 MB ring about twice a second): some 110 KB a second, so every line is in a
				 * snapshot before the ring comes round to it; a line cut at the ring's end comes whole in the next pass
				 */
				delay_for_interval(30, NSEC_PER_MSEC);
			}
		}
		n = (uint32_t)snprintf(line, sizeof(line), "icedrop: END %u pass=%u/%u\n", id, pass, drop_passes);
		(void)drop_line(line, n, usb);
	}
	if (usb || drop_mode == 2) {
		printf("icedrop: file %u sent: %u bytes, sha256 %s, %u lines x %u passes %s in %llu ms; %u waits for the ring, "
		    "%u lines given up, %llu console bytes dropped meanwhile\n", id, len, sum, lines + 2, drop_passes,
		    usb ? "over iceusb" : "through printf", (now_us() - t0) / 1000, drop_waits, drop_given_up,
		    ring_drops - drops0);
	}
	lck_mtx_lock(&drop_lock);
	drop_busy = false;
	lck_mtx_unlock(&drop_lock);
	thread_terminate(current_thread());
}

static int
drop_open(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	int error = 0;

	lck_mtx_lock(&drop_lock);
	if (drop_is_open || drop_busy) {
		error = EBUSY;
	} else {
		if (drop_buf == NULL) {
			drop_buf = (uint8_t *)kalloc_data(DROP_MAX, Z_WAITOK);
		}
		if (drop_buf == NULL) {
			error = ENOMEM;
		} else {
			drop_len = 0;
			drop_over = false;
			drop_is_open = true;
		}
	}
	lck_mtx_unlock(&drop_lock);
	return error;
}

static int
drop_write(__unused dev_t dev, struct uio *uio, __unused int ioflag)
{
	int error = 0;

	lck_mtx_lock(&drop_lock);
	while (error == 0 && uio_resid(uio) > 0) {
		user_ssize_t n = uio_resid(uio);

		if (!drop_is_open || drop_len >= DROP_MAX) {
			drop_over = drop_is_open;
			error = ENOSPC;
			break;
		}
		if (n > (user_ssize_t)(DROP_MAX - drop_len)) {
			n = DROP_MAX - drop_len;
		}
		if (n > 65536) {
			n = 65536;
		}
		error = uiomove((caddr_t)(drop_buf + drop_len), (int)n, uio);
		if (error == 0) {
			drop_len += (uint32_t)n;
		}
	}
	lck_mtx_unlock(&drop_lock);
	return error;
}

static int
drop_close(__unused dev_t dev, __unused int flags, __unused int type, __unused struct proc *p)
{
	thread_t thread;
	bool send;

	lck_mtx_lock(&drop_lock);
	send = drop_is_open && drop_len != 0;
	drop_is_open = false;
	if (send) {
		drop_busy = true;
		drop_id++;
	}
	lck_mtx_unlock(&drop_lock);
	if (send) {
		if (kernel_thread_start(drop_send, NULL, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		} else {
			printf("icedrop: no thread: file %u (%u bytes) not sent\n", drop_id, drop_len);
			lck_mtx_lock(&drop_lock);
			drop_busy = false;
			lck_mtx_unlock(&drop_lock);
		}
	}
	return 0;
}

static const struct cdevsw drop_cdevsw = {
	.d_open = drop_open, .d_close = drop_close, .d_read = eno_rdwrt, .d_write = drop_write,
	.d_ioctl = eno_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

/* from redwood_audio_init() (bsd_init: devfs is mounted): the node, only when the line asks for it */
void
hakios_iceland_drop_init(void)
{
	uint32_t rec = 0;
	int major;

	PE_parse_boot_argn("icedrop", &drop_mode, sizeof(drop_mode));
	PE_parse_boot_argn("icerec", &rec, sizeof(rec));
	if (drop_mode == 0 && rec == 1) {
		drop_mode = 1;
	}
	if (drop_mode != 1 && drop_mode != 2) {
		return;
	}
	major = cdevsw_add(-1, &drop_cdevsw);
	if (major < 0 || devfs_make_node(makedev(major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0622, "icedrop") == NULL) {
		printf("icedrop: /dev/icedrop cannot be made\n");
		return;
	}
	printf("icedrop: /dev/icedrop: a file written there and closed goes to the PC as text lines %s, %u pass(es), with its "
	    "SHA-256\n", drop_mode == 2 ? "through printf (icedrop=2)" : "over the USB console's ring alone (iceusb=1)",
	    drop_passes);
}

void
hakios_iceland_usbcon_init(void)
{
	thread_t thread;
	vm_offset_t r = 0;

	if (PE_parse_boot_argn("iceusbh", &h.bits, sizeof(h.bits)) && h.bits != 0) {
		/* lane E: iceusbh= (bsd/dev/hakios_iceland_usbh.h); this file's bits are HOST, HID, OTG and QEMU */
		h.cable = -1;
		h.back_s = 120;
		PE_parse_boot_argn("iceusbh_back", &h.back_s, sizeof(h.back_s));
		PE_parse_boot_argn("iceusbh_at", &h.at_s, sizeof(h.at_s));
		{
			uint32_t t8 = 0;        /* T8: iceusbh_t8=1 (default 0, not built in) */

			(void)PE_parse_boot_argn("iceusbh_t8", &t8, sizeof(t8));
			h.t8 = t8 == 1;
			if (h.t8) {
				note("iceusbh: t8: iceusbh_t8 1: in the host role the repeater gets 51=0e 53=07 54=05 55=03 57=05 (the device "
				    "list 51=0e 53=07 54=04 55=02 57=03 at the leave)%s\n", (h.bits & ICEUSBH_RPTR) ? "" :
				    "; but iceusbh 0x200 is off: nothing is written");
			}
		}
		{
			uint32_t dr = 0;        /* UP-usbdr: iceusb_drswap=1 (default 0, not built in) */

			(void)PE_parse_boot_argn("iceusb_drswap", &dr, sizeof(dr));
			h.drswap = dr == 1;
			if (h.drswap) {
				note("iceusbh: drswap: iceusb_drswap 1 (a data-role swap on the same connection allows the host role again; a refused "
				    "host start clears the debounce and is not repeated on the plug; counters on change)\n");
			}
		}
		h.u3ms = 3000;                          /* UH10 0x4000000: the window after an entry or a reset */
		if ((h.bits & ICEUSBH_QEMU) && ((__builtin_arm_rsr64("MIDR_EL1") >> 24) & 0xff) != 0x51 && h.mem == NULL) {
			h.qemu = true;
			h.bits &= ~ICEUSBH_OTG;
			if (h.bits & ICEUSBH_UH8) {
				note("iceusbh: UH8 in QEMU: m31 %u dsblclkgtng %u pcs_aon %u wcd9395 %u are the tablet's: skipped; "
				    "portsc look %u\n", !!(h.bits & ICEUSBH_M31HSD), !!(h.bits & ICEUSBH_CLKGT),
				    !!(h.bits & ICEUSBH_AON), !!(h.bits & ICEUSBH_LOOK), !!(h.bits & ICEUSBH_LOOK));
			}
			if (!(h.bits & ICEUSBH_LOOK)) {
				h.bits &= ~ICEUSBH_BUSLK;       /* UH9: the bus look rides on 0x10000's 5 s line */
			}
			if (h.bits & (ICEUSBH_UH9 | ICEUSBH_UH10 | ICEUSBH_UH11)) {
				uh9_say();                      /* in QEMU only the xHCI part of 0x100000 and 0x200000 act */
			}
			if (kernel_thread_start(qemu_thread, NULL, &thread) == KERN_SUCCESS) {
				thread_deallocate(thread);
			}
			return;
		}
		h.bits &= ~ICEUSBH_QEMU;
		if ((h.bits & ICEUSBH_OTG) && !(h.bits & ICEUSBH_TC)) {
			h.bits &= ~ICEUSBH_OTG;         /* the cable rule needs UCSI */
		}
		h.source = -1;
		if ((h.bits & ICEUSBH_APPLE) && (h.bits & ICEUSBH_HOST)) {
			/* USBH-B: macOS's stack in the host role; Apple's HID drivers take keyboards, so not our HID lines */
			h.apple = true;
			h.bits &= ~ICEUSBH_HID;
			h.smmu_on = true;
			/*
			 * DEVS U2 (7 Dec 2026, owner yes 7 Dec), iceusbh_dock=1 (built in, pexpert/arm/pe_builtin_args.c; iceusbh_dock=0
			 * on a line: the host role only while we source VBUS, as before): a powered dock - UCSI partner UFP (2) or cable +
			 * UFP (4) while it powers us (power direction "we sink") - is a USB peripheral too, so the gate opens for it
			 * (iceusbh_gate_open's sinkhost). The Type-C class keeps the data and power roles apart. Nothing else changes: no
			 * VBUS write (the 0x20 rule still needs USB online 0, so never while a dock powers us), no charger or PD write (PD
			 * stays at 9 V), and the own-bus guard keys on UCSI's power direction (iceusbh_own_bus: source == 1 only), so the
			 * battery thread still sees the dock's power as external. A DFP (a computer) never opens the gate.
			 * sheng first (DOCK1 correction): UniXNU QcomDwc3 cableChanged (QcomDwc3.cpp:625-636, BSD-2-Clause-Patent) takes
			 * the role from UCSI's partner type alone (UFP / cable + UFP -> host, DFP -> device), no power-direction test;
			 * caihong 5052611 and elden EldenUsbTypecRole.c the same; Linux ucsi_partner_change (facts only) too. Method of
			 * the gate change: yzddmr6/onepluspad-2pro-macos 0aacd48 "the role now follows the partner type whichever way
			 * VBUS flows" (BSD-2-Clause-Patent, Copyright yzddmr6; their dock-power.patch, no line taken). The dock's own PD
			 * stack makes the data-role swap; the gate's 1 s debounce lets it settle (piano PortRole.h; we send no SET_UOR).
			 * With it, ss_up keeps a DisplayPort plug at USB 2 (see there).
			 */
			{
				uint32_t dock = 0;

				(void)PE_parse_boot_argn("iceusbh_dock", &dock, sizeof(dock));
				h.sinkhost = dock != 0;
			}
			{
				/* DPX item 3 (built in =1; =0 on a line: DOCK1's USB 2 beside DP, as before) */
				uint32_t ssdp = 0;

				(void)PE_parse_boot_argn("iceusbh_ss_dp", &ssdp, sizeof(ssdp));
				h.ss_dp = ssdp == 1;
				{
					/* U1-usb: iceusb_ucsi (built in on; =0 on a line: the cable snapshot ends sessions as before) */
					uint32_t uc = 1;

					(void)PE_parse_boot_argn("iceusb_ucsi", &uc, sizeof(uc));
					h.ucsi_rule = uc != 0;
					note("iceusbh: ucsi: iceusb_ucsi %u (a host session ends only on a fresh UCSI connector status)\n", h.ucsi_rule);
				}
				note("iceusbh: dpx: iceusbh_ss_dp %u (USB3 beside 2-lane DP)\n", h.ss_dp);
			}
			{
				/* DPX item 4 (built in =1; =0 on a line: no USB DDR vote, as before) */
				uint32_t ddr = 0;

				(void)PE_parse_boot_argn("iceusbh_ddr", &ddr, sizeof(ddr));
				h.ddr = ddr == 1;
				note("iceusbh: dpx: iceusbh_ddr %u (the host role votes MC0 %u / %u kB/s AB / IB, kept through idle)\n", h.ddr,
				    USB_DDR_AB_KBPS, USB_DDR_IB_KBPS);
			}
			note("iceusbh: apple: macOS host stack (%s rule, smmu %u, sinkhost %u), no VBUS write\n",
			    (h.bits & ICEUSBH_OTG) ? "gate" : "time", h.smmu_on, h.sinkhost);
		}
		if (!(h.bits & ICEUSBH_HOST)) {
			h.bits &= ~(ICEUSBH_RPTR | ICEUSBH_DWC3 | ICEUSBH_SS | ICEUSBH_UH8 | ICEUSBH_UH9 | ICEUSBH_UH10 |
			    ICEUSBH_UH11);              /* USBH-D, UH8-11 */
		}
		if (!(h.bits & ICEUSBH_SS)) {
			h.bits &= ~(ICEUSBH_AON | ICEUSBH_DPCOM);       /* UH8, UH9: the USB3 PHY's (0x800) */
		}
		if (!(h.bits & ICEUSBH_LOOK)) {
			h.bits &= ~ICEUSBH_BUSLK;       /* UH9: the bus look rides on 0x10000's 5 s line */
		}
		if (h.bits & (ICEUSBH_UH9 | ICEUSBH_UH10 | ICEUSBH_UH11)) {
			uh9_say();
		}
		if (h.bits & ICEUSBH_UH8) {
			note("iceusbh: UH8: m31 hs-disconnect-tx %u, dwc3 dsblclkgtng (host) %u, qmp pcs_aon look %u, portsc look %u\n",
			    !!(h.bits & ICEUSBH_M31HSD), !!(h.bits & ICEUSBH_CLKGT), !!(h.bits & ICEUSBH_AON), !!(h.bits & ICEUSBH_LOOK));
		}
		if (h.bits & (ICEUSBH_VBUSNOW | ICEUSBH_RPTR | ICEUSBH_DWC3 | ICEUSBH_SS)) {
			note("iceusbh: USBH-D (Fedora's host steps): vbus-now %u, repeater tune %u, dwc3 host bits %u, USB3 PHY %u\n",
			    !!(h.bits & ICEUSBH_VBUSNOW), !!(h.bits & ICEUSBH_RPTR), !!(h.bits & ICEUSBH_DWC3), !!(h.bits & ICEUSBH_SS));
		}
	}
	if (!PE_parse_boot_argn("iceusb", &u.level, sizeof(u.level)) || u.level == 0 || u.state != S_OFF) {
		return;
	}
	if (u.level != 1) {
		h.bits &= ~ICEUSBH_HOST;                /* the host role needs the device bring-up (iceusb=1) first */
	}
	if ((h.bits & ICEUSBH_HOST) && (h.bits & ICEUSBH_M31HSD)) {
		m31_seq[M31_HSD][1] = m31_seq[M31_HSD][2] = 0x10;      /* UH8 0x1000: the reset table's row on */
	}
	u.steps = 7;
	u.trace = 24;
	PE_parse_boot_argn("iceusb_trace", &u.trace, sizeof(u.trace));
	if (u.level == 1) {
		/* USB1: piano's wait tiers and the core's interrupt (both off by default) */
		t1.on = iceirq_wanted("iceusb_tiers");
		t1.want = iceirq_wanted("iceusb_irq");
	}
	u.line_coding[1] = 0xc2;                        /* 115200 8N1, only reported */
	u.line_coding[2] = 0x01;
	u.line_coding[6] = 8;
	u.state = S_UP;
	if (u.level == 1) {
		if (kmem_alloc(kernel_map, &r, RING_BYTES, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) !=
		    KERN_SUCCESS) {
			note("iceusb: no ring\n");
			u.state = S_FAIL;
			return;
		}
		ring = (char *)r;
		if (hakios_icequiet(ICEQUIET_USBCON)) {
			/*
			 * QUIET8 (owner, 5 Dec: "Ssh should be the only live service in installed"): iceusb=1 stays on the line
			 * (the kit builder's word; the host role needs this bring-up), but the log has no tap: the ring stays
			 * empty, nothing is sent, and monitor_byte() takes nothing.
			 */
			note("iceusb: icequiet: the console carries no log and takes no command; the port's device and host roles are as before\n");
		} else {
			loader_log_tap_install(iceusb_tap);     /* the log so far first, then every character as it comes */
		}
	}
	note("iceusb: iceusb=%u smmu %u steps %#x trace %u: the USB thread starts\n", u.level, u.smmu, u.steps, u.trace);
	if (kernel_thread_start(usb_thread, NULL, &thread) != KERN_SUCCESS) {
		u.state = S_FAIL;
		return;
	}
	thread_deallocate(thread);
}

/*
 * From loader_return() (A3's re-entry, a panic's or reset-after's end), the other cores already off, interrupts maybe
 * off: what the ring still holds goes out (at most 2 s, only when the USB thread was not inside the gadget), then the
 * core halts with its events off and its event buffer forgotten. GDSC, clocks and PHY stay on: the re-entered U-Boot
 * finds the controller as ABL's fastboot hands it over (device role, halted) and initialises it as it does then.
 */
void
hakios_iceland_usbcon_quiesce(void)
{
	uint64_t until;
	uint32_t left;
	bool drained = false;

	if (u.state != S_RUN && u.state != S_UP) {
		return;
	}
	u.quiet = true;
	if (u.state == S_RUN && os_atomic_load(&in_op, acquire) == 0 && u.configured) {
		until = now_us() + 2000000;
		while (now_us() < until && u.configured && (ring_used() != 0 || u.ep[P_IN].busy)) {
			poll_events();
			pump();
		}
		drained = ring_used() == 0 && !u.ep[P_IN].busy;
	}
	left = ring != NULL ? ring_used() : 0;
	u.state = S_STOP;
	if (h.in_host && !h.qemu && u.powered && u.dwc != 0) {
		/* lane E: the loader gets the port back in the device role (as ABL's fastboot hands it over), the repeater's
		 * host clock off; the xHCI halted and reset first */
		xhci_stop();
		if (h.sm.on) {
			usbh_smmu_off(&h.sm);           /* USBH-B: the loader's stream 0x40 route as ABL left it */
		}
		repeater(false);
		core_role(2);
		if (h.ss) {
			pipe_utmi(true);                /* USBH-D: the loader's UTMI PIPE clock, the USB3 PHY down */
			ss_down();
		}
		h.in_host = false;
		note("iceusbh: quiesce: host role left\n");
	}
	if (h.t8_host && !h.in_host) {
		/* usb-8: stopped between the T8 flag and the host role's flag (inside an entry): the device list again */
		repeater(false);
		note("iceusbh: quiesce: T8 host values may have been in the repeater: device list again\n");
	}
	if (u.powered && u.dwc != 0) {
		set_bits(DWC(DCTL), RUN_STOP, 0);
		wait_bits(DWC(DSTS), DEVCTRLHLT, DEVCTRLHLT, 50000, 100);
		wr(DWC(DEVTEN), 0);
		wr(DWC(DALEPENA), 0);
		wr(DWC(GEVNTSIZ), 1u << 31);
		wr(DWC(GEVNTADRLO), 0);
		wr(DWC(GEVNTADRHI), 0);
		wr(DWC(GEVNTCOUNT), rd(DWC(GEVNTCOUNT)) & 0xfffc);
		note("iceusb: quiesce: %s, %u B not sent; in %llu B; halted (dsts %08x)\n", drained ? "drained" : "not drained",
		    left, u.in_bytes, rd(DWC(DSTS)));
	}
}
