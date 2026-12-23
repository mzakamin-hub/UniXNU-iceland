// SPDX-License-Identifier: BSD-2-Clause-Patent
// USBH-B (27 Nov 2026): macOS's own USB host stack on our DWC3 (iceusbh 0x80, bsd/dev/hakios_iceland_usbh.h; default off).
//
// What: in the host role (hakios_iceland_usbcon.c's role logic: lane E's core switch, piano's host gate), the controller's xHCI
// registers (usb@a600000's first 32 KiB, DWC3_XHCI_REGS_END) become IcelandUsbHostNub, and the 26C5035r collection's own
// AppleUSBXHCI starts on it as IcelandXhciHost; IOUSBHostFamily, AppleUSBHub, IOUSBHostHIDDevice and IOUSBMassStorageDriver (all
// prelink roots) take keyboards, mice, hubs and sticks as on a Mac.
//
// Provenance (BSD-2-Clause-Patent; written here after these, no Linux code):
// - The subclass, the nub and the way in and out are UniXNU-sheng QcomDwc3 (unixnu-research/QcomDwc3 45f5ed4 QcomDwc3.cpp:422-481
//   QcomDwc3Nub, :552-573 QcomDwc3Xhci, :697-722 enterHost, :646-650 leaveRole): three overrides (always-on power, the 64-bit
//   register pair low half read first / high half written first: Linux's write-64-hi-lo-quirk for every DWC3 host), a nub with an
//   IODeviceMemory of 0x8000 at the core, named usb-host0 with bus-number 0, and the core interrupt routed to it; a removed PCI
//   controller's path (terminate, synchronous) on the way out.
// - The collection binding is sheng's fixture (scripts/usb-xhci-26C5035r.json, c8f92b2) through gen_abi.py; piano
//   (lenzhang/UniXNU-xiaomipad8pro e76e8079 package/PianoXhciHost, data/usb-xhci/abi-26C5035r-mac17j.json) reached the same
//   three slots (292, 419, 421) on the same collection and found why 421 matters: the base class's 64-bit write reaches a 4-byte
//   helper in 26C5035r, so a ring above 4 GiB (most of our DRAM) would be latched with half an address.
// - Late registration (the metaclass after the AppleUSBXHCI kext is loaded): NativeNullEthernet's (sheng ShengEthernet's) way;
//   the object keeps no __mod_init_func (iokit/conf/Makefile.template NATIVE_LATE_FILES). Here at the first host entry only, so
//   with the bit off nothing of this file runs.
// - Our hardware: the interrupt is dwc_usb3 SPI 133 = INTID 165, level (kaanapali.dtsi:5020-5031), through our GIC driver
//   (osfmk/arm64/gic_v3_irq.c gic_v3_spi_attach / mask / unmask) instead of sheng's ArmCpu armcpu_spi_attach; the PHY, clocks,
//   repeater, VBUS override and role registers stay hakios_iceland_usbcon.c's (lane E); the SMMU context is its (usbh_smmu.h).
// Every register access of ours is one plain ldr / str (inline asm, the Gunyah rule of STATE 0z330).
// - UH11 (29 Nov 2026): DEVON and the power look follow breezeczz/UniXNU-caihong (BSD-2-Clause-Patent) package/PadUsbDwc3.cpp
//   ensureHostTreePower :892-924 and its host entry :951-959; written here, no register access added.
// - USB1 (01 Dec 2026, iceusb_irq=1, default off): INTID 165 handed between the roles (caihong PadUsbDwc3.cpp:525-567 routes the
//   one line to the active role; here the leave gives it back with gic_v3_spi_detach and the device role's iceirq client takes it);
//   the I/O interrupters' poll on piano's tier rule (UsbIdle.h), reads only (RTSOFF, DBOFF, IMAN of interrupters 1 and 2).
#include "OriginalUsbXhciABI.h"
#include <IOKit/IOLib.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOInterrupts.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/pwr_mgt/IOPM.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/OSKextLib.h>
#include <kern/thread_call.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>

extern "C" {
boolean_t ml_set_interrupts_enabled(boolean_t enable);
kern_return_t gic_v3_spi_attach(uint32_t intid, bool edge, void (*handler)(void *context, uint32_t intid), void *context);
void gic_v3_spi_mask(uint32_t intid);
void gic_v3_spi_unmask(uint32_t intid);
uint64_t gic_v3_spi_count(uint32_t intid);
void gic_v3_spi_detach(uint32_t intid);         // USB1: the line given back at the leave (iceusb_irq=1)
vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
// for hakios_iceland_usbcon.c (the USB thread): 0 started, negative the step that failed (nothing left behind)
int iceland_xhci_enter(void);
// QEMU only (iceusbh 0x40 + 0x80, refused on the tablet): the same on qemu-xhci's BAR0 and INTx, 64-bit registers low half first
int iceland_xhci_enter_at(uint64_t pa, uint32_t size, uint32_t intid, int lo_first);
void iceland_xhci_leave(void);
// [0] interrupts, [1] the host's power state, [2] IOUSBHostDevice count, [3] the last device's vid << 16 | pid, [4] state,
// [5] IOUSBHostHIDDevice count (keyboards, mice), [6] IOUSBMassStorageDriver count (sticks), [7] the nub's enableInterrupt
// calls, [8] its disableInterrupt calls, [9] interrupts that came while it was disabled (masked then), [10] calls of the I/O
// and isochronous interrupters' handlers (USBH-C), [11] polls (USBH-C)
void iceland_xhci_stats(uint32_t *out);
// the service plane under the host (its ports, their devices), two levels, logged: what Apple's driver made of the controller
void iceland_xhci_tree(void);
// UH11: every pass of the USB thread in the host role, ms since its entry: DEVON's walk, PMLOOK's +150 ms power look
void iceland_xhci_devon(uint32_t ms);
int get_preemption_level(void);
boolean_t ml_get_interrupts_enabled(void);
}

namespace {
constexpr uint64_t kCore = 0x0a600000;          // usb@a600000; xHCI 0x0000-0x7fff
constexpr uint32_t kIntid = 133 + 32;           // dwc_usb3, level
// 0: the tablet's (kCore, 0x8000, kIntid), unless iceland_xhci_enter_at (QEMU) set others. All zero-initialised: this object
// keeps no __DATA,__data of its own (datamove.py moves its __DATA,__const there).
uint64_t gBaseSet;
uint32_t gSizeSet, gIntidSet;
bool gLoFirst;                                  // QEMU's xHCI model latches a 64-bit register when its high half is written
inline uint32_t intid() { return gIntidSet ? gIntidSet : kIntid; }
volatile uint32_t gIrqs, gEnables, gDisables, gMaskedHits;
// USBH-C: what the controller is told about its own power (and others'), createPorts() calls and its last result
volatile uint32_t gToldSelf, gToldState, gToldOther, gCreateCalls, gCreateRc;
volatile uint32_t gSecCalls, gPolls;            // USBH-C: the I/O interrupters' handler calls, the polls
volatile uint32_t gServing;                     // USBH-C: 1 while someone runs IcelandUsbHostNub::secondary()
inline uint32_t ld32(volatile uint32_t *a)
{
	uint32_t v;
	__asm__ volatile ("ldr %w0, [%1]" : "=r" (v) : "r" (a) : "memory");
	return v;
}
inline void st32(volatile uint32_t *a, uint32_t v)
{
	__asm__ volatile ("str %w0, [%1]" : : "r" (v), "r" (a) : "memory");
}
inline void barrier()
{
	__asm__ volatile ("dsb sy" ::: "memory");
}
// UH10 (iceusbh 0x800000 WLOOK / 0x1000000 NOU3, with 0x80; bsd/dev/hakios_iceland_usbh.h): Apple's own 32-bit register writes
// (AppleUSBXHCI::regWrite32 / regOr32 / regAnd32, slots 420 / 422 / 424) seen on their way to the original: the bits of this host
// entry, Apple's mapping of the controller's first byte (learned from a write's physical address), CAPLENGTH, DBOFF, MaxPorts;
// the counts for the leave line (calls of each slot, PORTSC writes, U3 requests not passed, lines not said)
constexpr uint32_t kWlook = 0x800000, kNoU3 = 0x1000000;
uint32_t gLpmDrops;                             // U1-usb: Apple's PORTPMSC HLE writes dropped this entry
bool gLpmOff;                                   // U1-usb: iceusbh_lpm (built in: USB 2 hardware LPM off; =1 on a line: Apple's default)
uint32_t gUhBits, gCapLen, gDbOff, gPorts, gTries, gSaid, gUnsaid, gPsWrites, gHeld, gCalls[3];
uint64_t gVa0;
// UH11 (iceusbh 0x10000000 DEVON, 0x2000000 PMLOOK's power look; bsd/dev/hakios_iceland_usbh.h): the devices DEVON set this
// entry (their registry IDs' low halves, at most 8), the slot of the first EP0 doorbell, the +150 ms look said, DEVON's last
// walk after 31 s (ms), the entry's time
constexpr uint32_t kPmLook = 0x2000000, kDevOn = 0x10000000;
uint32_t gDevIds[8], gDevN, gEp0Slot, gGraceSaid, gDevLast;
uint64_t gEnterAt;
void uh11_look(const char *when);
// USB1 (01 Dec 2026, IRQ-PLAN P11; iceusb_irq=1, bsd/dev/hakios_iceland_usbcon.c's USB1 block): INTID 165 is the device role's
// too, so the leave gives the line back (gic_v3_spi_detach) and the next entry attaches it again (gRelease); and the I/O
// interrupters' poll takes piano's tier rule (UniXNU-piano 5ba8df86 package/PianoDwc3/UsbIdle.h: busy while there was activity
// in the last 200-odd ms, else a slower period; BSD-2-Clause-Patent, ported with attribution): gPollMs (4) while busy, gIdleMs
// (20) after 250 ms with no interrupter-0 interrupt, no IMAN.IP on interrupter 1 or 2 and no
// doorbell write of Apple's; a doorbell write while the poll idles re-arms it at gPollMs at once. Reads only (IMAN, RTSOFF,
// DBOFF through our own map of the window); every interrupter is still served on every poll exactly as before.
bool gRelease;
uint32_t gIdleMs, gSeenIrqs, gPollsIdle, gIpHits, gRearms;
volatile uint32_t gPollIdle;                    // 1 while the poll sleeps its idle period
uint64_t gBusyUntil, gHoldAbs, gDbPa;
vm_offset_t gRegs, gRt;
void arm_busy();                                // the poll armed at gPollMs (defined with the poll below)
// P123-66a (22 Dec 2026), iceusb_fastpoll (code default 1; =0 on a line: the fixed gPollMs poll as before): the poll runs every
// gFastMs (1 ms) only while there was activity within the last 100 ms (an interrupter-0 interrupt, IMAN.IP on interrupter 1 or 2,
// a doorbell that woke an idle poll), else at gPollMs (4 ms, today's value; or the idle period with iceusb_irq=1). So an idle
// keyboard or stick costs no more wakeups than before, and a transfer's events wait 1 ms, not 4, for their poll. Source: the
// finding that a 1 Gbit USB adapter ran 307 / 545 / 946 Mbit/s with the sister project's 1 / 0.5 / 0.25 ms timer
// (nwjq/Snapdragon-Hackintosh PR 66 and sqlsec PR 66; numbers only, the code is ours). Reads only, as the tiers above.
uint32_t gFastMs, gPollsFast, gPollsSlow, gFastSaid;
uint64_t gFastHoldAbs, gLastAct;
enum { kTierIdle, kTierSlow, kTierFast };
// which period the next poll gets (pure; 64-bit times, a last_act of 0 = no activity yet, one in the future counts as none)
inline int
poll_tier(uint64_t now, uint64_t busy_until, uint64_t last_act, uint64_t fast_hold, bool fast_on, bool idle_on)
{
	if (idle_on && now >= busy_until) return kTierIdle;
	if (fast_on && last_act != 0 && now >= last_act && now - last_act < fast_hold) return kTierFast;
	return kTierSlow;
}
}  // namespace

// UH10: the three overrides are assembly (their generated names have no parameters: OriginalUsbXhciABI.h, gen_abi.py): a BTI
// landing pad, the slot's index in w4, a branch to iceland_xhci_w32 with Apple's arguments as they came (x0 this, x1 base,
// w2 offset, w3 value); iceland_xhci_orig32 branches to the slot's original (its stub in native_xhci_stubs_26C5035r.s) with
// x0-x3 as given, and whatever the original returns in x0 goes back to Apple's caller.
extern "C" {
boolean_t ml_at_interrupt_context(void);
uint64_t kvtophys(vm_offset_t va);
uint64_t iceland_xhci_w32(void *self, uint64_t base, uint32_t offset, uint32_t value, uint32_t which);
uint64_t iceland_xhci_orig32(void *self, uint64_t base, uint32_t offset, uint32_t value, uint32_t which);
}
__asm__(
	"	.text\n"
	"	.p2align 2\n"
	"	.globl __ZN15IcelandXhciHost16opaque420_269576Ev\n"
	"	.private_extern __ZN15IcelandXhciHost16opaque420_269576Ev\n"
	"__ZN15IcelandXhciHost16opaque420_269576Ev:\n"
	"	.long 0xd503245f\n"
	"	mov w4, #0\n"
	"	b _iceland_xhci_w32\n"
	"	.globl __ZN15IcelandXhciHost16opaque422_143582Ev\n"
	"	.private_extern __ZN15IcelandXhciHost16opaque422_143582Ev\n"
	"__ZN15IcelandXhciHost16opaque422_143582Ev:\n"
	"	.long 0xd503245f\n"
	"	mov w4, #1\n"
	"	b _iceland_xhci_w32\n"
	"	.globl __ZN15IcelandXhciHost16opaque424_105561Ev\n"
	"	.private_extern __ZN15IcelandXhciHost16opaque424_105561Ev\n"
	"__ZN15IcelandXhciHost16opaque424_105561Ev:\n"
	"	.long 0xd503245f\n"
	"	mov w4, #2\n"
	"	b _iceland_xhci_w32\n"
	"	.globl _iceland_xhci_orig32\n"
	"	.private_extern _iceland_xhci_orig32\n"
	"_iceland_xhci_orig32:\n"
	"	.long 0xd503245f\n"
	"	cbz w4, 1f\n"
	"	cmp w4, #1\n"
	"	b.eq 2f\n"
	"	b __ZN12AppleUSBXHCI16opaque424_105561Ev\n"
	"1:	b __ZN12AppleUSBXHCI16opaque420_269576Ev\n"
	"2:	b __ZN12AppleUSBXHCI16opaque422_143582Ev\n");

// Apple's 32-bit write (which: 0 regWrite32 value, 1 regOr32 bits, 2 regAnd32 mask): to a root port's PORTSC (CAPLENGTH +
// 0x400 + 0x10 * (port - 1)) it is said with what the register held before (WLOOK), and a U3 request (LWS, bit 16, with PLS 7:5
// = 3; regWrite32 / regOr32) goes without LWS (NOU3: PLS is written only with LWS, xHCI 1.2 5.4.8); a regWrite32 to the command
// doorbell (DBOFF) or to an EP0 doorbell (target 1) is said (WLOOK). Nothing from interrupt context, at most 128 lines a host
// entry; then the original does the write.
uint64_t
iceland_xhci_w32(void *self, uint64_t base, uint32_t offset, uint32_t value, uint32_t which)
{
	const uint64_t a = base + offset;
	gCalls[which] = gCalls[which] + 1;
	// USB1: a doorbell rung while the I/O interrupters' poll idles (a transfer or a command queued): the poll back to gPollMs now
	if (__atomic_load_n(&gPollIdle, __ATOMIC_ACQUIRE) && gDbPa) {
		const uint64_t pa = kvtophys((vm_offset_t)a);
		if (pa >= gDbPa && pa < gDbPa + 0x400 && __atomic_exchange_n(&gPollIdle, 0u, __ATOMIC_ACQ_REL)) {
			gRearms = gRearms + 1;
			gLastAct = mach_absolute_time();
			gBusyUntil = gLastAct + gHoldAbs;
			arm_busy();
		}
	}
	if ((gUhBits || gLpmOff) && !gVa0 && gTries < 64) {
		gTries = gTries + 1;
		const uint64_t core = gBaseSet ? gBaseSet : kCore, pa = kvtophys((vm_offset_t)a);
		if (pa >= core && pa < core + (gSizeSet ? gSizeSet : 0x8000)) {
			const uint64_t va0 = a - (pa - core);
			gCapLen = ld32(reinterpret_cast<volatile uint32_t *>(va0)) & 0xff;
			gPorts = ld32(reinterpret_cast<volatile uint32_t *>(va0 + 4)) >> 24;
			gDbOff = ld32(reinterpret_cast<volatile uint32_t *>(va0 + 0x14)) & ~3u;
			gVa0 = va0;
		}
	}
	if (gVa0) {
		const uint64_t r = a - gVa0, ps = gCapLen + 0x400;
		const bool can = gSaid < 128 && !ml_at_interrupt_context();
		// U1-usb (iceusbh_lpm; yz PR45, BSD-2-Clause-Patent; our DT usb2-lpm-disable + has-lpm-erratum): PORTPMSC (port set +4)
		// HLE (bit 16, USB 2 Hardware LPM Enable) is never written set, so Apple's USB 2 ports stay out of L1. write / or only.
		if (gLpmOff && which != 2 && r >= ps && r < ps + 0x10ull * gPorts && ((r - ps) & 0xf) == 4 && (value & (1u << 16))) {
			value &= ~(1u << 16);
			gLpmDrops = gLpmDrops + 1;
		}
		if (r >= ps && r < ps + 0x10ull * gPorts && !((r - ps) & 0xf)) {
			const uint32_t was = ld32(reinterpret_cast<volatile uint32_t *>(a)), w = value;
			gPsWrites = gPsWrites + 1;
			if ((gUhBits & kNoU3) && which != 2 && (value & (1u << 16)) && ((value >> 5) & 0xf) == 3) {
				value &= ~(1u << 16);
				gHeld = gHeld + 1;
			}
			if ((gUhBits & kWlook) || w != value) {
				if (can) {
					gSaid = gSaid + 1;
					IOLog("iceusbh: uh10 ps %u: %08x Apple %s %08x%s\n", (unsigned)((r - ps) >> 4) + 1, was,
					    which == 0 ? "write" : which == 1 ? "or" : "and", w,
					    w != value ? ": U3 NOT PASSED (written without LWS)" : "");
				} else {
					gUnsaid = gUnsaid + 1;
				}
			}
		} else if ((gUhBits & kWlook) && which == 0 && r >= gDbOff && r < gDbOff + 0x400ull &&
		    (r == gDbOff || (value & 0xff) == 1)) {
			if (can) {
				gSaid = gSaid + 1;
				IOLog("iceusbh: uh10 db %u: %08x\n", (unsigned)((r - gDbOff) >> 2), value);
			} else {
				gUnsaid = gUnsaid + 1;
			}
		}
		// UH11 (PMLOOK): the first EP0 doorbell of this entry (a device slot, target 1), before it is written: the power
		// states as Apple queues its first transfer; only in thread context with preemption on (the look takes the
		// registry's lock)
		if (!gEp0Slot && which == 0 && r > gDbOff && r < gDbOff + 0x400ull && (value & 0xff) == 1) {
			gEp0Slot = (uint32_t)((r - gDbOff) >> 2);
			if ((gUhBits & kPmLook) && !ml_at_interrupt_context() && ml_get_interrupts_enabled() &&
			    get_preemption_level() == 0) {
				char w[12];
				snprintf(w, sizeof(w), "ep0 %u", gEp0Slot);
				uh11_look(w);
			}
		}
	}
	return iceland_xhci_orig32(self, base, offset, value, which);
}

// The controller's provider: the register window and the core interrupt in the IOService terms IOInterruptEventSource uses
// (sheng QcomDwc3Nub). One nub at a time: it exists only while the host role does.
// USBH-C (27 Nov): THREE interrupt sources. AppleUSBXHCI requires 3 interrupters (26C5035r start 0xfffffe000b457680: "%d
// interrupters supported, 3 are required") and asks its provider for one interrupt source each (start 0xfffffe000b456150..
// 4564d4: getInterruptType(i) for i = 0.., source 0 primaryFilterInterrupt, 1 ioFilterInterrupt, 2
// isochronousFilterInterrupt); the transfers' events go to interrupter 1 / 2. Our controller has ONE line (dwc_usb3 SPI 133;
// QEMU: INTx, which only interrupter 0 raises), so with one source the I/O events were never served (QEMU uhc1: the stick's
// bulk commands timed out after 10 s, "pipe stalled"). Source 0 stays the level line; sources 1 and 2 are edge sources
// served on the same line after source 0, and by a poll every 4 ms with interrupts off, as
// the line would; one server at a time (the other skips).
class IcelandUsbHostNub : public IOService {
	OSDeclareDefaultStructors(IcelandUsbHostNub)
	struct Source {
		IOInterruptAction action;
		OSObject *target;
		void *refcon;
		volatile bool enabled;
	};
	static constexpr int kSources = 3;
	Source fSrc[kSources] = {};
	static void primary(void *context, uint32_t);
	void apply() { if (fSrc[0].enabled && fSrc[0].action) gic_v3_spi_unmask(intid()); else gic_v3_spi_mask(intid()); }
public:
	void secondary();                               // interrupts off: the I/O and isochronous interrupters' handlers
	bool hasSecondary() const { return fSrc[1].action || fSrc[2].action; }
	IOReturn getInterruptType(int source, int *type) override
	{
		if (source < 0 || source >= kSources || !type) return kIOReturnNoInterrupt;
		*type = source == 0 ? kIOInterruptTypeLevel : kIOInterruptTypeEdge;
		return kIOReturnSuccess;
	}
	IOReturn registerInterrupt(int source, OSObject *owner, IOInterruptAction handler, void *context) override;
	IOReturn unregisterInterrupt(int source) override
	{
		if (source < 0 || source >= kSources) return kIOReturnNoInterrupt;
		fSrc[source].enabled = false;
		if (source == 0) apply();
		__asm__ volatile ("dmb ish" ::: "memory");
		fSrc[source].action = nullptr; fSrc[source].target = nullptr; fSrc[source].refcon = nullptr;
		__asm__ volatile ("dmb ish" ::: "memory");
		for (uint32_t spin = 0; source != 0 && spin < 10000000 && __atomic_load_n(&gServing, __ATOMIC_ACQUIRE); spin++) {
		}                                       // a secondary() in flight on another CPU finishes first
		return kIOReturnSuccess;
	}
	IOReturn enableInterrupt(int source) override
	{
		if (source < 0 || source >= kSources) return kIOReturnNoInterrupt;
		if (source == 0) gEnables = gEnables + 1;
		fSrc[source].enabled = true;
		if (source == 0) apply();
		return kIOReturnSuccess;
	}
	IOReturn disableInterrupt(int source) override
	{
		if (source < 0 || source >= kSources) return kIOReturnNoInterrupt;
		if (source == 0) gDisables = gDisables + 1;
		fSrc[source].enabled = false;
		if (source == 0) apply();
		return kIOReturnSuccess;
	}
};
OSDefineMetaClassAndStructors(IcelandUsbHostNub, IOService)

namespace {
IcelandUsbHostNub *volatile gActive;            // the nub the line goes to (nullptr: masked)
bool gLineAttached;
thread_call_t gPoll;
uint32_t gPollMs;                               // the I/O interrupters' poll (4 ms)
void poll(thread_call_param_t, thread_call_param_t);
void
arm_poll_ms(uint32_t ms)
{
	uint64_t deadline;
	if (!gPoll || !gPollMs) return;
	clock_interval_to_deadline(ms, kMillisecondScale, &deadline);
	thread_call_enter_delayed(gPoll, deadline);
}
void
arm_poll()
{
	arm_poll_ms(gPollMs);
}
}

void
IcelandUsbHostNub::secondary()
{
	if (__atomic_exchange_n(&gServing, 1u, __ATOMIC_ACQUIRE)) {
		return;                                 // being served on another CPU (or this one, under us)
	}
	for (int s = 1; s < kSources; s++) {
		const IOInterruptAction action = fSrc[s].action;
		OSObject *const target = fSrc[s].target;
		void *const refcon = fSrc[s].refcon;
		if (fSrc[s].enabled && action) {
			gSecCalls = gSecCalls + 1;
			action(target, refcon, this, s);
		}
	}
	__atomic_store_n(&gServing, 0u, __ATOMIC_RELEASE);
}

namespace {
// thread call: the I/O interrupters served as their line would, with interrupts off; again while the nub has them
void
poll(thread_call_param_t, thread_call_param_t)
{
	IcelandUsbHostNub *self = gActive;
	if (!self || !self->hasSecondary()) return;
	gPolls = gPolls + 1;
	bool busy = false;
	if (gIdleMs || gFastMs) {                       // USB1 / P123-66a: activity since the last poll (reads only)
		const uint32_t irqs = gIrqs;
		const bool ip = gRt && ((ld32(reinterpret_cast<volatile uint32_t *>(gRt + 0x40)) |
		    ld32(reinterpret_cast<volatile uint32_t *>(gRt + 0x60))) & 1u);     // IMAN.IP of interrupters 1 and 2
		if (ip) gIpHits = gIpHits + 1;
		busy = ip || irqs != gSeenIrqs;
		gSeenIrqs = irqs;
	}
	const boolean_t was = ml_set_interrupts_enabled(FALSE);
	self->secondary();
	ml_set_interrupts_enabled(was);
	if (!gIdleMs && !gFastMs) {
		arm_poll();
		return;
	}
	const uint64_t now = mach_absolute_time();
	if (busy) {
		gLastAct = now;
		gBusyUntil = now + gHoldAbs;
	}
	const int tier = poll_tier(now, gBusyUntil, gLastAct, gFastHoldAbs, gFastMs != 0, gIdleMs != 0);
	const bool idle = tier == kTierIdle;
	if (idle) gPollsIdle = gPollsIdle + 1;
	if (tier == kTierFast) {
		gPollsFast = gPollsFast + 1;
		if (!gFastSaid) {
			gFastSaid = 1;
			IOLog("iceusbh: ipoll: first activity: the poll runs every %u ms for 100 ms after activity, else every %u ms\n", gFastMs,
			    gPollMs);
		}
	} else if (tier == kTierSlow) {
		gPollsSlow = gPollsSlow + 1;
	}
	if (gIdleMs) __atomic_store_n(&gPollIdle, idle ? 1u : 0u, __ATOMIC_RELEASE);
	if (idle) {
		uint64_t deadline;
		clock_interval_to_deadline(gIdleMs, kMillisecondScale, &deadline);
		thread_call_enter_delayed(gPoll, deadline);
	} else {
		arm_poll_ms(tier == kTierFast ? gFastMs : gPollMs);
	}
}

// USB1: from Apple's doorbell write (any context): the poll at gPollMs from now (a pending idle deadline replaced)
void
arm_busy()
{
	arm_poll();
}
}

// interrupt context (gic_v3_irq.c): the level line to the active nub's handler, which masks it (disableInterrupt) until the
// work loop has served the event ring (IOInterruptEventSource for a level source); then the I/O and isochronous interrupters
void
IcelandUsbHostNub::primary(void *, uint32_t)
{
	IcelandUsbHostNub *self = gActive;
	gIrqs = gIrqs + 1;
	if (self && self->fSrc[0].enabled && self->fSrc[0].action) {
		self->fSrc[0].action(self->fSrc[0].target, self->fSrc[0].refcon, self, 0);
		self->secondary();
	} else {
		gMaskedHits = gMaskedHits + 1;
		gic_v3_spi_mask(intid());
	}
}

IOReturn
IcelandUsbHostNub::registerInterrupt(int source, OSObject *owner, IOInterruptAction handler, void *context)
{
	if (source < 0 || source >= kSources || !handler) return kIOReturnNoInterrupt;
	Source &src = fSrc[source];
	if (src.action) return kIOReturnNoResources;
	src.target = owner; src.refcon = context; src.enabled = false;
	__asm__ volatile ("dmb ish" ::: "memory");
	src.action = handler;
	if (source != 0) {
		if (!gPoll) gPoll = thread_call_allocate(poll, nullptr);
		arm_poll();
		return kIOReturnSuccess;
	}
	if (!gLineAttached) {
		if (gic_v3_spi_attach(intid(), false, primary, nullptr) != KERN_SUCCESS) {
			src.action = nullptr;
			return kIOReturnNoResources;
		}
		gLineAttached = true;
	}
	apply();
	return kIOReturnSuccess;
}

// Host mode: Apple's xHCI driver as it is on a PCI controller, with what a DWC3 host needs (sheng QcomDwc3Xhci, unchanged in
// substance; the accesses are ours).
class IcelandXhciHost : public AppleUSBXHCI {
	OSDeclareDefaultStructors(IcelandXhciHost)
public:
	// With no Type-C transport of Apple's, an idle root port lets the controller fall to a state nothing wakes it from; the
	// role follows the cable, so this controller exists only with a peripheral on it: kPowerStateOn while it exists.
	uint32_t XHCI_DESIRED_POWER() override { return 3; }
	// write-64-hi-lo-quirk: a 64-bit register is two 32-bit accesses; read low then high, write high then low.
	uint64_t XHCI_READ64(void *base, uint32_t offset) override
	{
		volatile uint32_t *at = reinterpret_cast<volatile uint32_t *>(static_cast<uint8_t *>(base) + offset);
		const uint64_t low = ld32(at);
		return low | (uint64_t)ld32(at + 1) << 32;
	}
	void XHCI_WRITE64(void *base, uint32_t offset, uint64_t value) override
	{
		volatile uint32_t *at = reinterpret_cast<volatile uint32_t *>(static_cast<uint8_t *>(base) + offset);
		if (gLoFirst) {                         // QEMU only
			st32(at, (uint32_t)value);
			barrier();
			st32(at + 1, (uint32_t)(value >> 32));
			barrier();
			return;
		}
		st32(at + 1, (uint32_t)(value >> 32));
		barrier();
		st32(at, (uint32_t)value);
		barrier();
	}
	// USBH-C (27 Nov): the root ports. AppleUSBHostController::powerStateDidChangeTo (IOUSBHostFamily 26C5035r
	// 0xfffffe000b24f838) makes them only when told that the controller ITSELF reached maxPowerState() (3, kPowerStateOn):
	// it runs createPorts() (slot 360) on the work loop, then tells its clients and asks for defaultPowerState(). Our kernel
	// tells it that only with IOServicePM.cpp's D8 fix (iceland_pm_overrides). Both calls go to the original unchanged;
	// we only count what it is told and what createPorts() returns, for the lines.
	IOReturn powerStateDidChangeTo(IOPMPowerFlags caps, unsigned long state, IOService *who) override
	{
		if (who == this) {
			gToldSelf = gToldSelf + 1;
			gToldState = (uint32_t)state;
		} else {
			gToldOther = gToldOther + 1;
		}
		return AppleUSBXHCI::powerStateDidChangeTo(caps, state, who);
	}
	// UH10: AppleUSBXHCI::regWrite32 / regOr32 / regAnd32 (slots 420 / 422 / 424), defined in assembly above (iceland_xhci_w32)
	void XHCI_WRITE32() override;
	void XHCI_OR32() override;
	void XHCI_AND32() override;
	IOReturn XHCI_CREATE_PORTS() override
	{
		const IOReturn r = AppleUSBXHCI::XHCI_CREATE_PORTS();
		uint32_t made, count;
		gCreateCalls = gCreateCalls + 1;
		gCreateRc = (uint32_t)r;
		census(&made, &count);
		IOLog("iceusbh: apple: createPorts %#x: %u of %u root ports made\n", (unsigned)r, made, count);
		return r;
	}
	// AppleUSBXHCI's own fields in the 26C5035r kext, read only (AppleUSBHostController::createPorts 0xfffffe000b259d64,
	// AppleUSBXHCI::createPorts 0xfffffe000b462ef4): +0x548 its AppleUSBHostPort array, +0x550 the root-port count
	void census(uint32_t *made, uint32_t *count) const
	{
		const uint8_t *self = reinterpret_cast<const uint8_t *>(this);
		void *const *ports = *reinterpret_cast<void *const *const *>(self + 0x548);
		const uint32_t n = *reinterpret_cast<const uint32_t *>(self + 0x550);
		*count = n;
		*made = 0;
		for (uint32_t i = 0; ports && i < n && i < 32; i++) {
			*made += ports[i] != nullptr;
		}
	}
};
OSDefineMetaClassAndStructors(IcelandXhciHost, AppleUSBXHCI)

extern kmod_info_t g_kernel_kmod_info;
extern "C" void iceland_xhci_static_init(void) __asm__("__GLOBAL__sub_I_IcelandXhciHost.cpp");

namespace {
int gState;                                     // 0 not yet, 1 classes made, < 0 the step that failed (for good)
IcelandUsbHostNub *gNub;
IcelandXhciHost *gHost;

// once: the AppleUSBXHCI kext loaded (its library IOUSBHostFamily with it), then our two metaclasses
int
classes(void)
{
	if (gState != 0) return gState;
	const OSReturn loaded = OSKextLoadKextWithIdentifier("com.apple.driver.usb.AppleUSBXHCI");
	void *handle = nullptr;
	if (loaded != kOSReturnSuccess && loaded != kOSKextReturnStartStopError) {
		gState = -1;
	} else if (!(handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name))) {
		gState = -2;
	} else {
		iceland_xhci_static_init();
		gState = OSMetaClass::postModLoad(handle) ? -3 : 1;
	}
	if (gState < 0) IOLog("iceusbh: apple: classes not made (%d, kext load %x)\n", gState, loaded);
	return gState;
}

uint32_t
since_ms()
{
	uint64_t ns;
	absolutetime_to_nanoseconds(mach_absolute_time() - gEnterAt, &ns);
	return (uint32_t)(ns / 1000000);
}

// UH11 PMLOOK, read only (caihong PadUsbDwc3.cpp:889-891: IOPMrootDomain's CurrentPowerState is 0 there): the root domain's
// power state, the host's, then each root port under the host (service plane order) as <port state>:<its device's state>
// ('-' no device); getPowerState() of named objects only (no dump)
void
uh11_look(const char *when)
{
	char ports[64];
	uint32_t len = 0;
	IOService *root = IOService::getPMRootDomain();
	ports[0] = 0;
	OSIterator *it = gHost ? gHost->getChildIterator(gIOServicePlane) : nullptr;
	while (OSObject *o = it ? it->getNextObject() : nullptr) {
		IOService *port = OSDynamicCast(IOService, o);
		if (!port || !port->metaCast("AppleUSBHostPort") || len + 6 >= sizeof(ports)) continue;
		IORegistryEntry *c = port->copyChildEntry(gIOServicePlane);
		IOService *dev = OSDynamicCast(IOService, c);
		const char d = dev && dev->metaCast("IOUSBHostDevice") ? (char)('0' + dev->getPowerState() % 10) : '-';
		len += (uint32_t)snprintf(ports + len, sizeof(ports) - len, " %u:%c", (unsigned)(port->getPowerState() % 10), d);
		OSSafeReleaseNULL(c);
	}
	OSSafeReleaseNULL(it);
	IOLog("iceusbh: uh11 pm %s +%u ms: root %u host %u ports%s\n", when, since_ms(), root ? (unsigned)root->getPowerState() : 99u,
	    gHost ? (unsigned)gHost->getPowerState() : 99u, ports);
}

// UH11 DEVON, caihong ensureHostTreePower (PadUsbDwc3.cpp:892-924, its device half :906-919; BSD-2-Clause-Patent): an IOUSBHostDevice under a root port of
// ours whose power state is under 2 is told its port reached 3 with kIOPMPowerOn, then set to 2 by its own setPowerState; once a
// device (its registry ID) an entry, at most 8. Apple's driver methods only, called from the USB thread.
void
devon_walk()
{
	uint32_t n = 0;
	OSIterator *it = gHost ? gHost->getChildIterator(gIOServicePlane) : nullptr;
	while (OSObject *o = it ? it->getNextObject() : nullptr) {
		IOService *port = OSDynamicCast(IOService, o);
		if (!port || !port->metaCast("AppleUSBHostPort")) continue;
		n++;
		IORegistryEntry *c = gDevN < 8 ? port->copyChildEntry(gIOServicePlane) : nullptr;
		IOService *dev = OSDynamicCast(IOService, c);
		if (dev && dev->metaCast("IOUSBHostDevice")) {
			const uint32_t id = (uint32_t)dev->getRegistryEntryID(), was = dev->getPowerState();
			bool seen = false;
			for (uint32_t k = 0; k < gDevN; k++) seen = seen || gDevIds[k] == id;
			if (was < 2 && !seen) {
				gDevIds[gDevN++] = id;
				(void)dev->powerStateDidChangeTo(kIOPMPowerOn, 3, port);
				const IOReturn r = dev->setPowerState(2, dev);
				IOLog("iceusbh: uh11 devon port %u: %u -> 2 (%x) +%u ms\n", n, was, (unsigned)r, since_ms());
			}
		}
		OSSafeReleaseNULL(c);
	}
	OSSafeReleaseNULL(it);
}
}  // namespace

// UH11: from the USB thread's pass (ms since the host entry): PMLOOK's look once at +150 ms (caihong's grace), DEVON every pass
// from +150 ms to +31 s, then every 5 s
void
iceland_xhci_devon(uint32_t ms)
{
	if (!gHost || ms < 150) return;
	if ((gUhBits & kPmLook) && !gGraceSaid) {
		gGraceSaid = 1;
		uh11_look("grace");
	}
	if (!(gUhBits & kDevOn) || (ms > 31000 && ms - gDevLast < 5000)) return;
	gDevLast = ms;
	devon_walk();
}

// sheng enterHost: the nub on the platform, the line to it, our class allocated, attached and started on it
int
iceland_xhci_enter(void)
{
	if (classes() < 0) return -1;
	if (gNub) return -2;
	gPollMs = 4;                                    // USBH-C: the I/O interrupters' poll (ms; 0: none)
	uint32_t w = 0;                                 // UH10: this entry's WLOOK / NOU3 (Apple maps the controller anew)
	PE_parse_boot_argn("iceusbh", &w, sizeof(w));
	gUhBits = (w & 0x80) ? w & (kWlook | kNoU3 | kPmLook | kDevOn) : 0;     // UH11: + PMLOOK's look, DEVON
	gVa0 = 0;
	gTries = gSaid = gUnsaid = gPsWrites = gHeld = gCalls[0] = gCalls[1] = gCalls[2] = 0;
	gDevN = gEp0Slot = gGraceSaid = gDevLast = 0;
	{
		// U1-usb: built in on (USB 2 hardware LPM off, as the owner's Linux leaves it); iceusbh_lpm=1 on a line = Apple's default
		uint32_t lpm = 0;
		gLpmOff = !(PE_parse_boot_argn("iceusbh_lpm", &lpm, sizeof(lpm)) && lpm == 1);
		gLpmDrops = 0;
		IOLog("iceusbh: lpm: %s (USB 2 hardware LPM %s; PORTPMSC HLE writes dropped, UsbHostControllerUSB2LPMPolicy 0)\n",
		    gLpmOff ? "HLC masked" : "left at Apple's default (iceusbh_lpm=1)", gLpmOff ? "off" : "on");
	}
	gEnterAt = mach_absolute_time();
	// USB1 (iceusb_irq=1): the line given back at the leave; the poll's idle period and its activity hints (reads only)
	uint32_t ui = 0;
	PE_parse_boot_argn("iceusb_irq", &ui, sizeof(ui));
	gRelease = ui != 0;
	__atomic_store_n(&gPollIdle, 0u, __ATOMIC_RELEASE);
	gIdleMs = 0;
	gBusyUntil = 0;
	gSeenIrqs = gIrqs;
	gPollsIdle = gIpHits = gRearms = 0;
	{
		// P123-66a: the 1 ms tier (built in on; iceusb_fastpoll=0 on a line = the fixed gPollMs poll as before)
		uint32_t fp = 1;
		PE_parse_boot_argn("iceusb_fastpoll", &fp, sizeof(fp));
		gFastMs = fp != 0 && gPollMs ? 1 : 0;
		gPollsFast = gPollsSlow = gFastSaid = 0;
		gLastAct = 0;
		nanoseconds_to_absolutetime(100ull * 1000000ull, &gFastHoldAbs);
		if (gFastMs) {
			IOLog("iceusbh: ipoll: iceusb_fastpoll=1: %u ms for 100 ms after activity, else %u ms%s\n", gFastMs, gPollMs,
			    gRelease ? " (idle period below)" : "");
		}
	}
	if ((gRelease || gFastMs) && gPollMs) {
		gIdleMs = gRelease ? 20 : 0;
		nanoseconds_to_absolutetime(250ull * 1000000ull, &gHoldAbs);
		const uint64_t core = gBaseSet ? gBaseSet : kCore;
		const uint32_t size = gSizeSet ? gSizeSet : 0x8000;
		if (!gRegs) gRegs = ml_io_map((vm_offset_t)core, size);
		gRt = 0;
		gDbPa = 0;
		if (gRegs) {
			const uint32_t rts = ld32(reinterpret_cast<volatile uint32_t *>(gRegs + 0x18)) & ~0x1fu;
			const uint32_t dbo = ld32(reinterpret_cast<volatile uint32_t *>(gRegs + 0x14)) & ~3u;
			if (rts && rts + 0x80 <= size) gRt = gRegs + rts;
			if (dbo && dbo + 0x400 <= size) gDbPa = core + dbo;
		}
		if (gRelease) {
			IOLog("iceusbh: ipoll: iceusb_irq=1: the I/O interrupters' poll %u ms, %u ms after 250 ms with no activity; RTSOFF %s, "
			    "doorbells %s; INTID %u goes back to the device role at the leave\n", gPollMs, gIdleMs, gRt ? "read" : "NOT read",
			    gDbPa ? "found" : "NOT found", intid());
		} else if (!gRt) {
			IOLog("iceusbh: ipoll: iceusb_fastpoll: RTSOFF NOT read, the tier sees interrupter-0 interrupts only\n");
		}
	}
	IcelandUsbHostNub *nub = OSTypeAlloc(IcelandUsbHostNub);
	IODeviceMemory *range = IODeviceMemory::withRange(gBaseSet ? gBaseSet : kCore, gSizeSet ? gSizeSet : 0x8000);
	OSArray *ranges = range ? OSArray::withObjects((const OSObject **)&range, 1) : nullptr;
	OSData *zero = OSData::withBytes("\0\0\0\0", 4);
	IOService *platform = IOService::getPlatform();
	int step = 0;
	if (!nub || !nub->init() || !ranges || !zero || !platform) {
		step = -3;
	} else {
		nub->setDeviceMemory(ranges);
		nub->setName("usb-host0");
		nub->setProperty("bus-number", zero);
		if (!nub->attach(platform)) {
			step = -4;
		} else {
			nub->registerService();
			gActive = nub;
			__asm__ volatile ("dmb ish" ::: "memory");
			IcelandXhciHost *host = OSTypeAlloc(IcelandXhciHost);
			if (!host || !host->init()) {
				step = -5;
			} else if (gLpmOff && !host->setProperty("UsbHostControllerUSB2LPMPolicy", 0ull, 32)) {      // U1-usb: yz PR45's property
				step = -5;
			} else if (!host->attach(nub)) {
				step = -6;
			} else if (!host->start(nub)) {
				host->detach(nub);
				step = -7;
			} else {
				gHost = host;
				gHost->retain();
			}
			OSSafeReleaseNULL(host);
		}
	}
	OSSafeReleaseNULL(ranges); OSSafeReleaseNULL(range); OSSafeReleaseNULL(zero);
	if (step == 0) {
		gNub = nub;
		if (gUhBits & kPmLook) uh11_look("in");          // UH11: at the host entry (caihong: host entry, grace, polls)
		if (gUhBits & kDevOn) devon_walk();
		return 0;
	}
	gActive = nullptr;
	gic_v3_spi_mask(intid());
	if (nub) {
		if (step <= -5) nub->terminate(kIOServiceSynchronous);
		nub->release();
	}
	__atomic_store_n(&gPollIdle, 0u, __ATOMIC_RELEASE);
	if (gRelease && gLineAttached) {                // USB1: the device role takes INTID 165 again after this
		gic_v3_spi_detach(intid());
		gLineAttached = false;
		IOLog("iceusbh: apple: INTID %u given back (start failed, iceusb_irq=1)\n", intid());
	}
	return step;
}

int
iceland_xhci_enter_at(uint64_t pa, uint32_t size, uint32_t intid, int lo_first)
{
	if (gNub || gLineAttached) return -2;           // once, before any tablet use of the line
	gBaseSet = pa; gSizeSet = size; gIntidSet = intid; gLoFirst = lo_first != 0;
	return iceland_xhci_enter();
}

// sheng leaveRole (host): a removed PCI controller's path, the family stops its devices and the controller; the line masked
void
iceland_xhci_leave(void)
{
	if (!gNub) return;
	gNub->terminate(kIOServiceSynchronous);
	// USBH-C: the line and the poll off before the nub goes (the family has unregistered its handlers by now)
	gActive = nullptr;
	__asm__ volatile ("dmb ish" ::: "memory");
	gic_v3_spi_mask(intid());
	__atomic_store_n(&gPollIdle, 0u, __ATOMIC_RELEASE);
	if (gPoll) thread_call_cancel_wait(gPoll);
	if (gIdleMs) {
		IOLog("iceusbh: ipoll: %u polls this boot; this entry %u at the idle %u ms, IMAN.IP seen %u, doorbell wakes %u\n", gPolls,
		    gPollsIdle, gIdleMs, gIpHits, gRearms);
	}
	if (gFastMs) {
		// P123-66a: the proof of the switching: polls at 1 ms and at the slow period this entry (time = count x period), IMAN.IP seen
		IOLog("iceusbh: ipoll: fast tier this entry: %u polls at %u ms (%u ms), %u at %u ms (%u ms), %u idle; IMAN.IP seen %u\n",
		    gPollsFast, gFastMs, gPollsFast * gFastMs, gPollsSlow, gPollMs, gPollsSlow * gPollMs, gPollsIdle, gIpHits);
	}
	if (gRelease && gLineAttached) {
		// USB1 (iceusb_irq=1): no handler of ours runs after this; the device role attaches INTID 165 through iceirq next
		gic_v3_spi_detach(intid());
		gLineAttached = false;
		IOLog("iceusbh: apple: INTID %u given back to the device role (iceusb_irq=1)\n", intid());
	}
	if (gLpmOff) {
		IOLog("iceusbh: lpm: HLC masked: %u PORTPMSC HLE writes dropped this entry\n", gLpmDrops);
	}
	if (gUhBits) {
		IOLog("iceusbh: uh10: Apple wrote PORTSC %u times, %u U3 requests not passed, %u lines not said; write / or / and calls "
		    "%u %u %u; base %s\n", gPsWrites, gHeld, gUnsaid, gCalls[0], gCalls[1], gCalls[2], gVa0 ? "found" : "NOT FOUND");
	}
	OSSafeReleaseNULL(gHost);
	gNub->release();
	gNub = nullptr;
}

void
iceland_xhci_tree(void)
{
	if (!gHost) return;
	unsigned n = 0;
	OSIterator *it = gHost->getChildIterator(gIOServicePlane);
	while (OSObject *o = it ? it->getNextObject() : nullptr) {
		IORegistryEntry *c = OSDynamicCast(IORegistryEntry, o);
		if (!c || ++n > 16) continue;
		unsigned kids = 0;
		char names[160] = "";
		OSIterator *k = c->getChildIterator(gIOServicePlane);
		while (OSObject *g = k ? k->getNextObject() : nullptr) {
			if (++kids <= 3 && strlen(names) < sizeof(names) - 40) {
				strlcat(names, " ", sizeof(names));
				strlcat(names, g->getMetaClass()->getClassName(), sizeof(names));
			}
		}
		OSSafeReleaseNULL(k);
		IOService *svc = OSDynamicCast(IOService, c);
		IOLog("iceusbh: apple: tree %u: %s \"%s\" (state %x busy %u): %u below:%s\n", n, c->getMetaClass()->getClassName(),
		    c->getName(), svc ? (unsigned)svc->getState() : 0, svc ? (unsigned)svc->getBusyState() : 0, kids, names);
	}
	OSSafeReleaseNULL(it);
	IOLog("iceusbh: apple: tree: %u under %s (busy %u)\n", n, gHost->getName(), (unsigned)gHost->getBusyState());
	// USBH-C: the root ports Apple's driver holds, what it was told of its own power, createPorts() calls and result
	uint32_t made, count;
	gHost->census(&made, &count);
	IOLog("iceusbh: apple: root ports %u of %u; told of itself %u (last state %u), of others %u; createPorts %u (last %#x)\n",
	    made, count, gToldSelf, gToldState, gToldOther, gCreateCalls, gCreateRc);
}

// what the system's stack enumerated (sheng hostStats): how many devices now, the last one's vendor and product
void
iceland_xhci_stats(uint32_t *out)
{
	out[0] = gIrqs;
	out[7] = gEnables;
	out[8] = gDisables;
	out[9] = gMaskedHits;
	out[10] = gSecCalls;
	out[11] = gPolls;
	out[1] = gHost ? (uint32_t)gHost->getPowerState() : 0xff;
	out[2] = 0;
	out[4] = (uint32_t)gState;
	OSDictionary *match = IOService::serviceMatching("IOUSBHostDevice");
	OSIterator *devices = match ? IOService::getMatchingServices(match) : nullptr;
	while (OSObject *object = devices ? devices->getNextObject() : nullptr) {
		IORegistryEntry *entry = OSDynamicCast(IORegistryEntry, object);
		OSNumber *vendor = entry ? OSDynamicCast(OSNumber, entry->getProperty("idVendor")) : nullptr;
		OSNumber *product = entry ? OSDynamicCast(OSNumber, entry->getProperty("idProduct")) : nullptr;
		out[2]++;
		if (vendor && product) out[3] = vendor->unsigned32BitValue() << 16 | (product->unsigned32BitValue() & 0xffffu);
	}
	OSSafeReleaseNULL(devices);
	OSSafeReleaseNULL(match);
	static const char *const kinds[2] = {"IOUSBHostHIDDevice", "IOUSBMassStorageDriver"};
	for (unsigned k = 0; k < 2; k++) {
		OSDictionary *m = IOService::serviceMatching(kinds[k]);
		OSIterator *it = m ? IOService::getMatchingServices(m) : nullptr;
		out[5 + k] = 0;
		while (it && it->getNextObject()) out[5 + k]++;
		OSSafeReleaseNULL(it);
		OSSafeReleaseNULL(m);
	}
}
