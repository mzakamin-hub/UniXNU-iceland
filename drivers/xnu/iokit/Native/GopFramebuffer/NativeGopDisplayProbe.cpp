// SPDX-License-Identifier: BSD-2-Clause-Patent
// iceland disp-1: the board side of UniXNU GopFramebuffer's NativeLegacyDisplay (iokit/Native/GopFramebuffer, b0d812d unchanged):
// the late registration of its class, the firmware framebuffer's nub, the start, the support the display declares extern, and a
// swap report in the kernel log. macOS only.
//
// From UniXNU-sheng 6880068 package/LegacyDisplayProbe.cpp (native_legacy_display_probe :494-520 and the late probe's display part
// :642-739: the nub with the boot framebuffer's device memory, "NativeGOPFramebuffer", the dot pitch, the /arm-io display-subsystem
// node of phase 4, probe/attach/start; native_legacy_gop_mapping_observed's unit scale :437-484; the guard :485-492) and its
// scripts/build-gop-legacy-display-27.py:330-382 (the default surface factory, the surface's allocation). Shortened: the observers
// count into the report below instead of sheng's diagnostic page; the GPU hand-off presenter (NativeGOPPresenter, fb-gpu=1) is not
// built, so every frame takes the display's own CPU copy (native_legacy_gpu_offer answers no); the direct scanout and Adreno fences
// it may ask for answer "none" (dpu-scanout stays 0).
//
// When: IOKitBSDInit() calls native_gop_display_probe() right after it publishes IOBSD (as SoftwareAES and the null en0): the
// IOSurface root matches on IOBSD, and the display's start needs it. The family kexts (IOMobileGraphicsFamily, IOSurface, IOAVFamily)
// have no personality on this board and are loaded first, so the parent class exists before NativeLegacyDisplay's metaclass is made
// (a late object: iokit/conf/Makefile.template NATIVE_LATE_FILES).
//
// Switch: offline-legacy-gop=1 (the display's own gate of startHardware; sheng's line) starts it; without it nothing runs. The rest of
// the display's switches are its own (offline-legacy-register/-validate/-transfer/-cpu-present/-pm/-phase=4/-unit-scale, vsync).
// Lines start with "disp: ".
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <libkern/OSKextLib.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSDictionary.h>
#include <kern/thread.h>
#include <kern/task.h>
#include <sys/proc.h>
#include <pexpert/pexpert.h>
#include <mach/kmod.h>
/* kit2 QUIET8 (osfmk/arm64/loader_return.c): icequiet (default 1; icequiet=0 on a line: loud) turns a family of lines off; 0x02 = the periodic statistics */
extern "C" uint32_t hakios_icequiet(uint32_t family);
#define ICEQUIET_STATS  0x02u
#define icequiet_stat(print, ...) do { if (!hakios_icequiet(ICEQUIET_STATS)) { print(__VA_ARGS__); } } while (0)

#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX

extern kmod_info_t g_kernel_kmod_info;
extern "C" void native_legacy_display_static_init(void) __asm__("__GLOBAL__sub_I_NativeLegacyDisplay.cpp");
extern "C" IOService *native_legacy_display_allocate(void);
extern "C" void proc_selfname(char *, int);
extern "C" void native_gop_display_probe(void);

// bound to the collection's IOSurface (gen_abi.py; the fixture's bindings and checks)
extern "C" IOMemoryDescriptor *native_legacy_surface_descriptor(OSObject *);
extern "C" OSObject *native_legacy_surface_create(OSObject *, void *, OSDictionary *);
extern "C" IOReturn native_legacy_surface_allocate(OSObject *);
extern "C" uint64_t native_legacy_surface_width(OSObject *), native_legacy_surface_height(OSObject *);
extern "C" uint64_t native_legacy_surface_stride(OSObject *);
extern "C" uint32_t native_legacy_surface_format(OSObject *), native_legacy_surface_planes(OSObject *);
extern "C" volatile uint32_t native_legacy_formats[10];
extern "C" volatile uint32_t native_legacy_swapstat[16];
extern "C" uint32_t native_legacy_notify_types(const void *display);
extern "C" volatile uint64_t (*native_legacy_ring)[2];
extern "C" volatile uint32_t native_legacy_ring_cap, native_legacy_ring_count;
extern "C" volatile uint64_t native_legacy_phase[6];
extern "C" volatile uint64_t native_legacy_views[6];
extern "C" unsigned int vm_page_wire_count;     /* osfmk/vm/vm_resident.c (as iokit/Kernel/RedwoodGPU.cpp reads it) */
extern "C" volatile uint64_t native_legacy_gpuwait[3];
extern "C" volatile uint32_t native_legacy_direct[14];
extern "C" volatile uint32_t native_legacy_fence250;   // kernel C2 d: direct-path fence waits that reached 250 ms, alone
extern "C" volatile uint64_t native_legacy_lock[12];       // w6-perf vsync-lock=1 (NativeLegacyDisplay.cpp)
extern "C" int hakios_iceland_dpout_lazy(void (*create)(void));   /* bsd/dev/hakios_iceland_dpu.c */
extern "C" bool hakios_iceland_gpu_agx_up(void);             /* bsd/dev/hakios_iceland_gpu.c (bsd/conf/files: standard) */
extern "C" uint32_t hakios_iceland_gpu_agx_last(void);
extern "C" uint32_t hakios_iceland_gpu_agx_retired(void);

namespace {
// What happened, for the report (plain counters; the display's own rings stay in memory)
volatile int gStage;                       // 0 not run ... 10 started; negative: the step that failed
volatile uint32_t gAccepted, gRefused, gLastReason, gTransfers, gTransferFails, gRetired, gCopies, gFrames, gBlank;
volatile uint32_t gClients, gClientFails, gPmCalls, gVsync[6], gFallbacks, gRegistrations;
volatile uint64_t gCopyTicks, gCopyBytes, gCopyMax;
volatile int gPmStatus = -1;
IOService *gDisplay, *gNub;
IORegistryEntry *gUnitScaleChosen;
bool gUnitScaleAdded, gUnitRotationAdded;

uint64_t ticksToUs(uint64_t ticks)
{
	uint64_t ns = 0;
	absolutetime_to_nanoseconds(ticks, &ns);
	return ns / 1000;
}

// sheng :36-52
void finishUnitScalePolicy(bool keep)
{
	if (gUnitScaleChosen && !keep) {
		if (gUnitScaleAdded) {
			gUnitScaleChosen->removeProperty("display-scale");
		}
		if (gUnitRotationAdded) {
			gUnitScaleChosen->removeProperty("display-rotation");
		}
	}
	OSSafeReleaseNULL(gUnitScaleChosen);
	gUnitScaleAdded = gUnitRotationAdded = false;
}

bool publishOrMatchWord(IORegistryEntry *entry, const char *key, uint32_t value, bool &added)
{
	OSObject *previous = entry->getProperty(key);
	if (previous) {
		OSData *data = OSDynamicCast(OSData, previous);
		uint32_t word = 0;
		if (!data || data->getLength() != sizeof(word)) {
			return false;
		}
		memcpy(&word, data->getBytesNoCopy(), sizeof(word));
		return word == value;
	}
	OSData *data = OSData::withBytes(&value, sizeof(value));
	bool result = data && entry->setProperty(key, data);
	OSSafeReleaseNULL(data);
	added = result;
	return result;
}

bool videoUsable(PE_Video &video)
{
	return !PE_current_console(&video) && video.v_baseAddr && video.v_width && video.v_height && video.v_depth == 32 &&
	       !video.v_rotate && video.v_width <= 16384 && video.v_height <= 16384 && video.v_rowBytes >= video.v_width * 4 &&
	       video.v_rowBytes <= UINT64_MAX / video.v_height;
}

// Every 10 s while anything changes, for 20 minutes: the swaps the compositor submitted, accepted and refused, the frames copied.
void report(void *, wait_result_t)
{
	char last[256] = "", lastPace[240] = "", lastLock[240] = "";
	uint64_t phaseBefore[6] = {};
	for (unsigned round = 1; round <= 120; round++) {
		IOSleep(10 * 1000);
		char line[320], pace[240];
		// The pace of the newest swaps, from the display's event ring (event 1: validated, 6: retired): the gaps between validations
		// tell a clocked compositor (even gaps) from one that presents as fast as it renders; hold is validation to retirement.
		uint64_t gapMin = 0, gapMax = 0, gapSum = 0, holdSum = 0, before = 0, validated = 0;
		unsigned gaps = 0, holds = 0;
		if (native_legacy_ring_cap) {
			const uint32_t end = native_legacy_ring_count, mask = native_legacy_ring_cap - 1;
			for (uint32_t i = end > 512 ? end - 512 : 0; i != end; i++) {
				const uint64_t at = native_legacy_ring[i & mask][0], event = native_legacy_ring[i & mask][1] >> 56;
				if (event == 1) {
					if (before && at > before) {
						const uint64_t gap = at - before;
						gapMin = (!gaps || gap < gapMin) ? gap : gapMin;
						gapMax = gap > gapMax ? gap : gapMax;
						gapSum += gap;
						gaps++;
					}
					before = validated = at;
				} else if (event == 6 && validated && at >= validated) {
					holdSum += at - validated;
					holds++;
					validated = 0;
				}
			}
		}
		const volatile uint32_t *f = native_legacy_formats;
		const volatile uint32_t *s = native_legacy_swapstat;
		// kicks: the family's kickSwapQueue calls, refused (not ready / no validated head); vsync: timer started, armed, sent (on
		// macOS: ticks), idle
		snprintf(line, sizeof(line), "%u swaps accepted (bgra %u, half %u), %u refused (last reason %u, format %08x), %u copied "
		    "(%llu us mean, %llu us max), %u retired, %u clients (%u refused), kicks %u (not ready %u, no head %u), "
		    "vsync start %u armed %u sent %u idle %u",
		    gAccepted, f[0] + f[1], f[2], gRefused, gLastReason, f[4], gCopies,
		    gCopies ? ticksToUs(gCopyTicks) / gCopies : 0ULL, ticksToUs(gCopyMax), gRetired, gClients, gClientFails,
		    s[1], s[3], s[4], gVsync[4], gVsync[0], gVsync[1], gVsync[2]);
		if (strcmp(line, last)) {
			icequiet_stat(IOLog, "disp: %u s: %s\n", round * 10, line);
			strlcpy(last, line, sizeof(last));
		}
		// A line of its own (the first one stays as the runs' tools know it; their evidence keeps 240 columns of a line): the late
		// ticks; notify: the notification types with a client, one bit a type (bit 5: vsync); gap: min/mean/max between the
		// newest validations; hold: validation to retirement
		// phases: this round's copied swaps, their mean time from validation to the kick, for the surface's view, its cleaning
		// before the copy and its release, in us; views: the kept views mapped this round (fb-view=1; 0 once each surface has one)
		uint64_t ph[6];
		for (unsigned i = 0; i < 6; i++) {
			const uint64_t total = native_legacy_phase[i];
			ph[i] = total - phaseBefore[i];
			phaseBefore[i] = total;
		}
		const uint64_t n = ph[0] ? ph[0] : 1;
		snprintf(pace, sizeof(pace), "vsync late %u, notify %#x, gap %llu/%llu/%llu us of %u, hold %llu us, phases "
		    "%llu/%llu/%llu/%llu us of %llu, views %llu", gVsync[3],
		    native_legacy_notify_types(gDisplay), gapMin, gaps ? gapSum / gaps : 0ULL, gapMax, gaps, holds ? holdSum / holds : 0ULL,
		    ph[1] / n, ticksToUs(ph[2]) / n, ticksToUs(ph[3]) / n, ticksToUs(ph[4]) / n, ph[0], ph[5]);
		if (strcmp(pace, lastPace)) {
			icequiet_stat(IOLog, "disp: %u s: pace: %s\n", round * 10, pace);
			strlcpy(lastPace, pace, sizeof(lastPace));
		}
		// fb-view=1's kept views, every round once one was mapped (a leak would show as live views or mapped bytes growing):
		// live now and the bytes they map; mapped and dropped in all (dropped because their surface was freed elsewhere / idle);
		// the kernel's wired pages (vm_page_wire_count) beside them
		// dpu-direct=1: flips, surfaces mapped / failed, latch mean / longest, fallbacks to the copy, GPU fence waits (mean, cut at 50 ms)
		const volatile uint32_t *x = native_legacy_direct;
		if (x[0] || x[2]) {
			icequiet_stat(IOLog, "disp: %u s: direct: %u flips, %u mapped (%u failed, %u let go), latch %u/%u us, %u copied instead, "
			    "fence waits %u (%u us mean, %u cut); %u reached 250 ms\n", round * 10, x[0], x[1], x[2], x[6], x[0] ? x[5] / x[0] : 0, x[4], x[7],
			    x[9], x[9] ? x[10] / x[9] : 0, x[12], native_legacy_fence250);
		}
		// vsync-lock=1 (w6-perf), since the start: ticks placed by the panel's phase / by its period only / by the tick's own clock;
		// stops when idle and starts after; the panel's measured period (and rate); refreshes a tick; the mean distance of a refresh
		// start from the earlier ones' grid; the mean time since the refresh began at a tick; late ticks; whether the phase was dropped
		const volatile uint64_t *k = native_legacy_lock;
		if (k[0] || k[1] || k[2] || k[3]) {
			char lock[240];
			const uint64_t ps = k[5], centiHz = ps ? 100000000000000ull / ps : 0;
			snprintf(lock, sizeof(lock), "lock: ticks %llu phase, %llu period, %llu own; %llu stops, %llu starts; period %llu.%03llu us "
			    "(%llu.%02llu Hz) x%llu; phase error %llu us mean of %llu; %llu us after the refresh; %llu late%s", k[0], k[1], k[2],
			    k[3], k[4], ps / 1000000, (ps / 1000) % 1000, centiHz / 100, centiHz % 100, k[6], k[8] ? k[7] / k[8] : 0ULL, k[8],
			    k[0] ? k[9] / k[0] : 0ULL, k[10], k[11] ? "; phase dropped" : "");
			if (strcmp(lock, lastLock)) {
				icequiet_stat(IOLog, "disp: %u s: %s\n", round * 10, lock);
				strlcpy(lastLock, lock, sizeof(lastLock));
			}
		}
		// gpu: the copies that waited for the GPU's fence, their mean wait, the waits cut at 50 ms (all since the start)
		const volatile uint64_t *v = native_legacy_views, *g = native_legacy_gpuwait;
		if (v[2]) {
			icequiet_stat(IOLog, "disp: %u s: views %llu live, %llu MB mapped; %llu mapped, %llu dropped (%llu freed, %llu idle); wired %llu MB; "
			    "gpu waits %llu (%llu us mean, %llu cut)\n", round * 10, v[0], v[1] >> 20, v[2], v[3], v[4], v[5],
			    ((uint64_t)vm_page_wire_count * PAGE_SIZE) >> 20, g[0], g[0] ? g[1] / g[0] : 0ULL, g[2]);
		}
	}
	thread_terminate(current_thread());
}

__attribute__((noreturn)) void fail(int step, const char *why)
{
	gStage = -step;
	IOLog("disp: not started (step %d: %s)\n", step, why);
	thread_terminate(current_thread());
	__builtin_unreachable();
}

bool loadKext(const char *id)
{
	const OSReturn r = OSKextLoadKextWithIdentifier(id);
	if (r != kOSReturnSuccess && r != kOSKextReturnStartStopError) {
		IOLog("disp: %s not loaded (%#x)\n", id, r);
		return false;
	}
	return true;
}

// The class registration and the family kext loads wait on libkern's load lock, and they made the SystemOS container come up late:
// QEMU bars 1 and 2 panicked "offline owner SystemOS mount failed: 80" (the raw disk was selected before its APFS container was
// published). The display is needed by WindowServer, a minute or more after launchd: start once pid 1 is launchd, i.e. once
// load_init_program has mounted the SystemOS cryptex (kern_exec.c native_owner_cache_prepare), at most 180 s after IOBSD.
}  // namespace
extern "C" void native_wait_for_launchd(const char *who)
{
	for (unsigned tick = 0; tick < 360; tick++) {
		proc_t init = proc_find(1);
		char name[20] = {};
		if (init != nullptr) {
			proc_name(1, name, sizeof(name));
			proc_rele(init);
		}
		if (!strcmp(name, "launchd")) {
			IOLog("%s: launchd runs (%u ms after IOBSD): starting\n", who, tick * 500);
			IOSleep(2000);
			return;
		}
		IOSleep(500);
	}
	IOLog("%s: no launchd after 180 s: starting anyway\n", who);
}
namespace {

// iceland w4-scale: the OnePlus Pad 4's panel, 3392 x 2400 on a 13.2 inch diagonal: 4155 / 13.2 = 315 dots per inch
const uint32_t kIcelandPanelDpi = 315;
uint32_t gScaleAsked, gScaleDpi;

// iceland DP2, boot-arg icedpfake=1|2|3 (default 0 or absent: nothing here runs, no second nub, no second instance): DP stage S0,
// the fake external display, after piano's D6 (lenzhang/UniXNU-xiaomipad8pro 5ba8df86 docs/drivers/displayport.md 8.1,
// package/PianoDp/DpFake.h, BSD-2-Clause-Patent). Once the panel's display started: a second NativeLegacyDisplay on a nub of its own
// ("NativeDpFakeFramebuffer", no device memory: the display allocates a RAM surface), the nub's "icedpfake" property telling the
// display what it is (NativeLegacyDisplay.cpp startFake), its density 92 dots per inch (1920 px on 530 mm), and with phase 4 the same
// /arm-io "display-subsystem" node the panel's nub has (IOMobileFramebuffer.framework counts those nodes and waits for as many
// framebuffers), named dpfake-display. =1: connected from its start; =2: plugged 10 s after the panel's first accepted swap; =3:
// then unplugged 25 s later and plugged again 25 s after that. A start that fails takes the node out of /arm-io again (so
// WindowServer does not wait for it) and leaves the objects, as the panel's does. Lines "dpfake: ".
void startDpFake(unsigned mode, unsigned phase)
{
	const uint32_t dpi = 92;
	IOService *display = native_legacy_display_allocate();
	if (!display || !display->init()) {
		OSSafeReleaseNULL(display);
		IOLog("dpfake: icedpfake=%u: no display object\n", mode);
		return;
	}
	IOService *nub = new IOService;
	IOService *parent = IOService::getResourceService();
	IORegistryEntry *dtParent = nullptr;
	bool nubStarted = false, dtAttached = false, attached = false, started = false;
	if (nub && parent && nub->init()) {
		nub->setName("NativeDpFakeFramebuffer");
		nub->setProperty("icedpfake", (unsigned long long)mode, 32);
		if (OSData *pitch = OSData::withBytes(&dpi, sizeof(dpi))) {
			nub->setProperty("dot-pitch", pitch);
			pitch->release();
		}
		nubStarted = nub->attach(parent) && nub->start(parent);
		if (nubStarted && phase == 4) {
			dtParent = IORegistryEntry::fromPath("/arm-io", gIODTPlane);
			const char type[] = "display-subsystem";
			OSData *data = OSData::withBytes(type, sizeof(type));
			if (dtParent && data && nub->setProperty("device_type", data)) {
				nub->setName("dpfake-display", gIODTPlane);
				dtAttached = nub->attachToParent(dtParent, gIODTPlane);
			}
			OSSafeReleaseNULL(data);
		}
		if (nubStarted && (phase != 4 || dtAttached)) {
			SInt32 score = 0;
			if (display->probe(nub, &score) == display && (attached = display->attach(nub))) {
				started = display->start(nub);
			}
		}
	}
	if (!started) {
		if (dtAttached) {
			nub->detachFromParent(dtParent, gIODTPlane);
		}
		IOLog("dpfake: icedpfake=%u: the second display did not start: nub %d, /arm-io %d, attach %d, phase %u (its node is out of "
		    "/arm-io again; the panel goes on alone)\n", mode, nubStarted, dtAttached, attached, phase);
		OSSafeReleaseNULL(dtParent);
		return;
	}
	OSSafeReleaseNULL(dtParent);
	OSString *uuid = OSDynamicCast(OSString, display->getProperty("IOMFBUUID"));
	IOLog("dpfake: icedpfake=%u: the second display started on %s (/arm-io %s): IOMFBUUID %s\n", mode, nub->getName(),
	    dtAttached ? "dpfake-display" : "-", uuid ? uuid->getCStringNoCopy() : "-");
}

// icedpo_lazyreg: the DP-out display's start, called by the link's watch thread (bsd/dev/hakios_iceland_dpu.c) at the first link up
unsigned gDpOutPhase;
void createDpOut()
{
	startDpFake(4, gDpOutPhase);
}

void worker(void *, wait_result_t)
{
	native_wait_for_launchd("disp");
	PE_Video video = {};
	if (!videoUsable(video)) {
		fail(1, "no usable boot framebuffer (PE_current_console)");
	}
	IOLog("disp: boot framebuffer %llx %lux%lu, %lu B a row, depth %lu, display %lu\n", (unsigned long long)video.v_baseAddr,
	    video.v_width, video.v_height, video.v_rowBytes, video.v_depth, video.v_display);
	// the parent class, the surfaces and the timing elements: their kexts first (no personality on this board)
	if (!loadKext("com.apple.iokit.IOMobileGraphicsFamily") || !loadKext("com.apple.iokit.IOSurface") ||
	    !loadKext("com.apple.iokit.IOAVFamily")) {
		fail(2, "a family kext");
	}
	void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
	if (!handle) {
		fail(3, "preModLoad");
	}
	native_legacy_display_static_init();
	OSReturn meta = OSMetaClass::postModLoad(handle);
	if (meta) {
		IOLog("disp: postModLoad %#x\n", meta);
		fail(4, "the metaclass");
	}
	IOService *display = native_legacy_display_allocate();
	if (!display || !display->metaCast("IOMobileFramebufferLegacy") || !display->metaCast("IOMobileFramebuffer") || !display->init()) {
		OSSafeReleaseNULL(display);
		fail(5, "the display object");
	}
	// sheng :643-655: the IOSurface root (macOS leaves it unnamed: its class name)
	OSDictionary *matching = IOService::nameMatching("IOSurfaceRoot");
	IOService *surface = matching ? IOService::waitForMatchingService(matching, 10 * NSEC_PER_SEC) : nullptr;
	const bool surfaceFound = surface != nullptr;
	OSSafeReleaseNULL(surface);
	OSSafeReleaseNULL(matching);
	if (!surfaceFound) {
		display->release();
		fail(6, "no IOSurfaceRoot in 10 s");
	}
	// sheng :666-736: the nub on the boot framebuffer's memory, under the resources; the display-subsystem node for phase 4
	IOService *nub = new IOService;
	IODeviceMemory *memory = IODeviceMemory::withRange(video.v_baseAddr, video.v_rowBytes * video.v_height);
	OSArray *ranges = OSArray::withCapacity(1);
	IOService *parent = IOService::getResourceService();
	bool nubAttached = false, nubStarted = false, dtAttached = false, attached = false, started = false;
	IORegistryEntry *dtParent = nullptr;
	unsigned phase = 0;
	PE_parse_boot_argn("offline-legacy-phase", &phase, sizeof(phase));
	if (nub && memory && ranges && parent && nub->init()) {
		ranges->setObject(memory);
		nub->setDeviceMemory(ranges);
		nub->setName("NativeGOPFramebuffer");
		// the panel's density in dots per inch (gop-dpi=N), which the display turns into its physical size and WindowServer into its
		// default scale (sheng :674-681 hard-codes its own panel's 294); without it no size is published
		uint32_t dpi = 0;
		if (!PE_parse_boot_argn("gop-dpi", &dpi, sizeof(dpi))) {
			dpi = 0;
		}
		// iceland w4-scale, icedisp_scale=2: the desktop at two pixels a point, a Mac's built-in Retina display. It is the
		// default since the owner made 2x macOS's default: pexpert/arm/pe_builtin_args.c builds it in and the line wins,
		// so icedisp_scale=1 (or 0) asks for the display of no density again. The mode list stays the one panel-size mode
		// and the compositor's surface stays panel size; what changes is that the display now has a density (this panel's:
		// 3392 x 2400 on 13.2 inches is 315 dots per inch, icedisp_dpi=<50..1000> for another), so DisplayAttributes and
		// the EDID carry a physical size and selector 28 answers. WindowServer makes the 2x mode the default for a panel
		// that dense and the 1x mode for one of no size (UniXNU-sheng LegacyDisplayProbe.cpp:674-681, its macOS run40).
		// gop-dpi=N, when given, is the density as before; on a QEMU run the density is the bochs panel's and nothing else.
		uint32_t scale = 0;
		PE_parse_boot_argn("icedisp_scale", &scale, sizeof(scale));
		gScaleAsked = scale;
		if (scale == 2 && !dpi) {
			uint32_t own = 0;
			dpi = (PE_parse_boot_argn("icedisp_dpi", &own, sizeof(own)) && own >= 50 && own <= 1000) ? own : kIcelandPanelDpi;
		}
		gScaleDpi = dpi;
		if (dpi) {
			if (OSData *pitch = OSData::withBytes(&dpi, sizeof(dpi))) {
				nub->setProperty("dot-pitch", pitch);
				pitch->release();
			}
		}
		nubAttached = nub->attach(parent);
		nubStarted = nubAttached && nub->start(parent);
		if (nubStarted && phase == 4) {
			dtParent = IORegistryEntry::fromPath("/arm-io", gIODTPlane);
			const char type[] = "display-subsystem";
			OSData *data = OSData::withBytes(type, sizeof(type));
			if (dtParent && data && nub->setProperty("device_type", data)) {
				nub->setName("gop-display", gIODTPlane);
				dtAttached = nub->attachToParent(dtParent, gIODTPlane);
			}
			OSSafeReleaseNULL(data);
		}
		if (nubStarted && (phase != 4 || dtAttached)) {
			SInt32 score = 0;
			gStage = 7;
			if (display->probe(nub, &score) == display && (attached = display->attach(nub))) {
				gStage = 8;
				started = display->start(nub);
			}
		}
	}
	if (!started) {
		// Nothing is taken apart: a display whose start failed has already been stopped by its own start (startDisplay), and
		// freeing it runs the family's teardown on a half-made object (disp-1 bar 1: a panic seconds after a failed start). The
		// objects stay, unregistered; the nub too. One line says why.
		IOLog("disp: display not started: nub %d/%d, /arm-io %d, attach %d, phase %u, boot display %lu (the display needs 1)\n",
		    nubAttached, nubStarted, dtAttached, attached, phase, video.v_display);
		finishUnitScalePolicy(false);
		OSSafeReleaseNULL(dtParent);
		fail(9, "the display's start");
	}
	finishUnitScalePolicy(true);
	OSSafeReleaseNULL(dtParent);
	OSSafeReleaseNULL(ranges);
	OSSafeReleaseNULL(memory);
	gDisplay = display;
	gNub = nub;
	gStage = 10;
	OSObject *uuid = display->getProperty("IOMFBUUID");
	OSString *uuidText = OSDynamicCast(OSString, uuid);
	IOLog("disp: NativeLegacyDisplay started on %s (%lux%lu at %llx): IOMFBUUID %s, registered %u\n", nub->getName(),
	    video.v_width, video.v_height, (unsigned long long)video.v_baseAddr, uuidText ? uuidText->getCStringNoCopy() : "-",
	    gRegistrations);
	// iceland w4-scale: what the display tells WindowServer about its density, one line (the scale itself is WindowServer's choice)
	if (gScaleAsked && gScaleAsked != 2) {
		IOLog("disp: scale: icedisp_scale=%u is not a scale of this display (2 only): no density from it\n", gScaleAsked);
	}
	if (gScaleDpi) {
		IOLog("disp: scale: icedisp_scale=%u: %u dots per inch, a %lu x %lu mm panel (%lu x %lu cm in DisplayAttributes); "
		    "2 pixels a point looks like %lux%lu\n", gScaleAsked, gScaleDpi, video.v_width * 254 / gScaleDpi / 10,
		    video.v_height * 254 / gScaleDpi / 10, (video.v_width * 254 / gScaleDpi + 50) / 100,
		    (video.v_height * 254 / gScaleDpi + 50) / 100, video.v_width / 2, video.v_height / 2);
	} else {
		IOLog("disp: scale: no density (icedisp_scale is not 2 and no gop-dpi): the display has no physical size, as before\n");
	}
	// iceland DP2: the fake second display, only with icedpfake=1..3 (any other value: said, nothing made)
	unsigned dpfake = 0;
	unsigned dpout = 0;
	(void)PE_parse_boot_argn("icedpfake", &dpfake, sizeof(dpfake));
	(void)PE_parse_boot_argn("icedp_out", &dpout, sizeof(dpout));
	// S16 K6 DK-01 (icedpo_fakewin, built in =1; =0 off = the old order): icedp_out bit 0 WINS over icedpfake. dock1 (13 Dec) had
	// icedp_out with icedpfake=4 on the line (the k1-2 README's dock line): the old test below ("not with icedpfake=") then made no
	// DP-out display, no prep and no stream (:12373, the controller's checkered TPG held). With the word, icedp_out bit 0 makes the
	// one DP-out instance (icedpfake=4) whatever icedpfake says (=4: the same instance; =1|2|3: not made, the DP-out display only).
	unsigned fakewin = 1;
	(void)PE_parse_boot_argn("icedpo_fakewin", &fakewin, sizeof(fakewin));
	const bool outWins = fakewin != 0 && (dpout & 1) != 0 && dpfake != 0;
	if (outWins) {
		IOLog("dpfake: icedpo_fakewin: icedp_out=%u wins over icedpfake=%u: the DP-out display (icedpfake=4) only\n", dpout, dpfake);
	} else if (dpfake) {
		if (dpfake <= 3) {
			startDpFake(dpfake, phase);
		} else {
			IOLog("dpfake: icedpfake=%u is not 1, 2 or 3: no second display\n", dpfake);
		}
	}
	// iceland DP10: icedp_out bit 0 (the desktop on a DisplayPort monitor): the second display as icedpfake=4, unplugged until
	// bsd/dev/hakios_iceland_dpu.c's DP-out sees the link (NativeLegacyDisplay.cpp dpoPrep / dpoPlugCb); not with icedpfake=1..3
	// unless icedpo_fakewin (above) lets icedp_out win
	// icedpo_lazyreg (INST17R4: code default 0 = the old order, made here; =1 opts in): the DP-out display is made when the link first
	// comes up with a sink (hakios_iceland_dpu.c dpo_thread), not here. Made here, WindowServer opened it beside the panel with nothing
	// plugged (cinst17r1 1899 c-flips, 26.4 % late; icedp_out=0: 8, 17.2 %). Made late it is never opened at all: cdock3 (lazyreg 1) had
	// the display started, registered, matched and attached 65 s after WindowServer, with 0 opens, 0 modes and no picture on the
	// monitor, while cdock5 (lazyreg 0, the same kernel) had WindowServer open it at WindowServer's own start (21.0 s) and the
	// picture came at the plug. Nothing differs in how the two are made (the same startDpFake, the same registerService in the
	// family's start, registered / matched / active under the same nub in both ioreg dumps); WindowServer takes the displays that
	// exist when it starts and does not look again. =1 stays for a boot where it is known to be wanted. No watch (no icedp_out bit 0
	// start): made now, as before.
	if ((!dpfake || outWins) && (dpout & 1)) {
		unsigned lazy = 0;
		(void)PE_parse_boot_argn("icedpo_lazyreg", &lazy, sizeof(lazy));
		gDpOutPhase = phase;
		if (lazy != 0 && hakios_iceland_dpout_lazy(&createDpOut) == 0) {
			IOLog("dpfake: icedpo_lazyreg: the DP-out display (icedpfake=4) is made when the link first comes up\n");
		} else {
			startDpFake(4, phase);
		}
	}
	thread_t thread = nullptr;
	if (kernel_thread_start(report, nullptr, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
	thread_terminate(current_thread());
}
}  // namespace

extern "C" {
// ---- what NativeLegacyDisplay.cpp declares extern -----------------------------------------------------------------------
__attribute__((noreturn, noinline)) void native_legacy_backend_guard(unsigned slot, void *object, void *caller)
{
	panic("NativeLegacyDisplay: unclassified slot %u of %p called from %p (disp stage %d, %u accepted)", slot, object, caller,
	    gStage, gAccepted);
}

// sheng :437-484, the unit scale part (the boot-progress anchor is not built)
bool native_legacy_gop_mapping_observed(IOService *, IOMemoryMap *mapping, uint32_t width, uint32_t height)
{
	unsigned enabled = 0;
	PE_parse_boot_argn("offline-legacy-unit-scale", &enabled, sizeof(enabled));
	if (!enabled) {
		return true;
	}
	unsigned phase = 0;
	PE_parse_boot_argn("offline-legacy-phase", &phase, sizeof(phase));
	PE_Video video = {};
	if (enabled < 1 || enabled > 3 || phase != 4 || gUnitScaleChosen || PE_current_console(&video) ||
	    video.v_width != width || video.v_height != height || video.v_rotate || mapping->getPhysicalAddress() != video.v_baseAddr) {
		return false;
	}
	gUnitScaleChosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
	if (!gUnitScaleChosen || !publishOrMatchWord(gUnitScaleChosen, "display-scale", enabled, gUnitScaleAdded) ||
	    !publishOrMatchWord(gUnitScaleChosen, "display-rotation", (uint32_t)video.v_rotate, gUnitRotationAdded)) {
		finishUnitScalePolicy(false);
		return false;
	}
	IOLog("disp: GOP mapped %ux%u, display-scale %u\n", width, height, enabled);
	return true;
}

void native_legacy_registration_observed(IOService *)
{
	gRegistrations = gRegistrations + 1;
}

void native_legacy_swap_stage(unsigned)
{
}

static volatile int gClientPid;
void native_legacy_client_enter(task_t task, uint32_t)
{
	gClientPid = task ? proc_pid((proc_t)get_bsdtask_info(task)) : 0;
}

void native_legacy_client_observed(IOReturn status, IOUserClient *client)
{
	gClients = gClients + 1;
	if (status) {
		gClientFails = gClientFails + 1;
	}
	if (gClients <= 12) {
		char name[20] = {};
		proc_selfname(name, sizeof(name));
		IOLog("disp: %s[%d] opens the display: %#x %s\n", name, gClientPid, status,
		    client ? client->getMetaClass()->getClassName() : "-");
	}
}

void native_legacy_pm_observed(unsigned stage, IOReturn status, unsigned long ordinal)
{
	gPmCalls = gPmCalls + 1;
	gPmStatus = status;
	if (stage <= 2 && status) {
		IOLog("disp: power stage %u: %#x (state %lu)\n", stage, status, ordinal);
	}
}

void native_legacy_frame_observed(unsigned kind, uint64_t count, uint64_t minx, uint64_t miny, uint64_t maxx, uint64_t maxy)
{
	const uint32_t n = gFrames;
	gFrames = n + 1;
	if (kind == 1) {
		gBlank = gBlank + 1;
	}
	if (n < 6) {
		IOLog("disp: frame %u (%s): %llu lit pixels in (%llu,%llu)-(%llu,%llu)\n", n, kind ? "blank" : "copy", count, minx, miny, maxx, maxy);
	}
}

void native_legacy_frame_colors_observed(const uint32_t *, const uint64_t *, uint64_t)
{
}

/* NMR (b): the swaps this display accepted so far (iokit/Kernel/AGXAccelerator.cpp, agx-nmfb; P123-106: bsd/dev/hakios_iceland_backlight.c) */
extern "C" uint32_t native_gop_swaps_accepted(void);
uint32_t native_gop_swaps_accepted(void)
{
	return gAccepted;
}

// P123-106 (iceidle_busy=1, bsd/dev/hakios_iceland_backlight.c): nanoseconds since the last user event as macOS counts it, while a keyboard or a
// mouse that is not the tablet's own is attached (Bluetooth: bluetoothd's IOHIDUserDevice; USB); UINT64_MAX without one, or when macOS does
// not say. The time is IOHIDSystem's "HIDIdleTime": its event server resets it at every key, click and move (IOHIDSystem::setProperties,
// "IOHIDActivityUserIdle" 0). The attached device is asked for because macOS counts a turn of the tablet (our motion sensor's orientation
// event) as user activity too: without it the light would stay on in a bag. Read only: the registry, no hardware.
// Fact behind it: on macOS 27.3 a Bluetooth keyboard's keys and a mouse's moves reset HIDIdleTime, 7 of 7 (lenzhang/UniXNU-xiaomipad8pro
// docs/drivers/bluetooth.md 8.8, GPL-2.0-or-later: the fact only).
extern "C" uint64_t native_gop_user_idle_ns(void);
uint64_t native_gop_user_idle_ns(void)
{
	uint64_t ns = 0;
	bool external = false;
	OSDictionary *match = IOService::serviceMatching("IOHIDDevice");
	OSIterator *devices = match ? IOService::getMatchingServices(match) : nullptr;
	while (OSObject *object = devices && !external ? devices->getNextObject() : nullptr) {
		IOService *device = OSDynamicCast(IOService, object);
		OSObject *all = device && !device->metaCast("NativeIcelandHid") ? device->copyProperty("DeviceUsagePairs") : nullptr;
		OSArray *pairs = OSDynamicCast(OSArray, all);
		for (unsigned i = 0; pairs && i < pairs->getCount(); i++) {
			OSDictionary *pair = OSDynamicCast(OSDictionary, pairs->getObject(i));
			OSNumber *p = pair ? OSDynamicCast(OSNumber, pair->getObject("DeviceUsagePage")) : nullptr;
			OSNumber *u = pair ? OSDynamicCast(OSNumber, pair->getObject("DeviceUsage")) : nullptr;
			// HID Usage Tables, Generic Desktop: pointer 1, mouse 2, keyboard 6, keypad 7
			external |= p && u && p->unsigned32BitValue() == 1 && u->unsigned32BitValue() < 8 && (0xc6u >> u->unsigned32BitValue() & 1);
		}
		OSSafeReleaseNULL(all);
	}
	OSSafeReleaseNULL(devices);
	OSSafeReleaseNULL(match);
	if (external) {
		OSDictionary *system = IOService::serviceMatching("IOHIDSystem");
		IOService *events = system ? IOService::copyMatchingService(system) : nullptr;
		OSObject *idle = events ? events->copyProperty("HIDIdleTime") : nullptr;     // computed when it is serialized
		OSSerialize *text = idle ? OSSerialize::withCapacity(256) : nullptr;
		if (text && idle->serialize(text)) {
			// <integer size="64" ID="0">0x...</integer>
			const char *at = strnstr(text->text(), ">0x", text->getLength());
			for (at = at ? at + 3 : ""; (*at >= '0' && *at <= '9') || (*at >= 'a' && *at <= 'f'); at++) {
				ns = ns << 4 | (uint64_t)(*at <= '9' ? *at - '0' : *at - 'a' + 10);
			}
		}
		OSSafeReleaseNULL(text);
		OSSafeReleaseNULL(idle);
		OSSafeReleaseNULL(events);
		OSSafeReleaseNULL(system);
	}
	return ns ? ns : UINT64_MAX;    // (0: no such device, no answer, or macOS's event system is closed)
}

void native_legacy_swap_validation_observed(bool accepted, unsigned reason, const void *, const void *)
{
	if (accepted) {
		if (gAccepted == 0) {
			IOLog("disp: first swap accepted (reason %u): the compositor presents to this display\n", reason);
		}
		gAccepted = gAccepted + 1;
	} else {
		gRefused = gRefused + 1;
		gLastReason = reason;
		if (gRefused <= 4) {
			IOLog("disp: swap refused, reason %u\n", reason);
		}
	}
}

void native_legacy_surface_rejected(uint64_t width, uint64_t height, uint32_t format, uint32_t planes, uint64_t stride,
    uint64_t allocation, uint64_t bytes)
{
	if (gRefused <= 4) {
		IOLog("disp: refused surface %llux%llu format %08x planes %u stride %llu allocation %llu descriptor %llu\n", width, height,
		    format, planes, stride, allocation, bytes);
	}
}

bool native_legacy_prepare_scanout(void)
{
	return true;
}

void native_legacy_transfer_observed(IOReturn status, const void *, uint64_t)
{
	if (status == kIOReturnSuccess) {
		gTransfers = gTransfers + 1;
	} else if ((gTransferFails = gTransferFails + 1) <= 4) {
		IOLog("disp: copy not done: %#x\n", status);
	}
}

void native_legacy_copy_timing_observed(uint64_t ticks, uint64_t bytes)
{
	gCopies = gCopies + 1;
	gCopyTicks = gCopyTicks + ticks;
	gCopyBytes = gCopyBytes + bytes;
	if (ticks > gCopyMax) {
		gCopyMax = ticks;
	}
	if (gCopies == 1) {
		IOLog("disp: first frame copied: %llu bytes in %llu us\n", bytes, ticksToUs(ticks));
	}
}

void native_legacy_retirement_observed(IOService *)
{
	gRetired = gRetired + 1;
}

// no GPU hand-off presenter is built: the display copies every frame itself
bool native_legacy_gpu_offer(void *, IOMemoryDescriptor *, uint64_t, uint32_t, uint32_t, uint32_t)
{
	return false;
}

void native_legacy_gpu_fallback_observed(int)
{
	gFallbacks = gFallbacks + 1;
}

void native_legacy_vsync_observed(unsigned event, unsigned)
{
	if (event < 6) {
		gVsync[event] = gVsync[event] + 1;
	}
}

// ---- sheng's build-gop-legacy-display-27.py:343-374: the client's default surface, the surface's allocation -------------------
OSObject *native_legacy_default_surface_create(OSObject *root, uint32_t width, uint32_t height)
{
	if (!root || !width || !height || width > 16384 || height > 16384) {
		return nullptr;
	}
	const uint64_t stride = (uint64_t(width) * 4 + 127) & ~uint64_t(127);
	const uint64_t bytes = (stride * height + 4095) & ~uint64_t(4095);
	OSDictionary *properties = OSDictionary::withCapacity(6);
	if (!properties) {
		return nullptr;
	}
	const char *keys[] = {"IOSurfaceWidth", "IOSurfaceHeight", "IOSurfaceBytesPerRow", "IOSurfaceBytesPerElement",
		              "IOSurfacePixelFormat", "IOSurfaceAllocSize"};
	const uint64_t values[] = {width, height, stride, 4, 0x42475241, bytes};
	bool valid = true;
	for (unsigned i = 0; i < 6 && valid; ++i) {
		OSNumber *number = OSNumber::withNumber(values[i], 64);
		valid = number && properties->setObject(keys[i], number);
		OSSafeReleaseNULL(number);
	}
	OSObject *surface = valid ? native_legacy_surface_create(root, nullptr, properties) : nullptr;
	properties->release();
	if (!surface) {
		IOLog("disp: default surface: the factory failed\n");
		return nullptr;
	}
	IOReturn status = native_legacy_surface_allocate(surface);
	IOMemoryDescriptor *memory = native_legacy_surface_descriptor(surface);
	valid = status == kIOReturnSuccess && memory && memory->getLength() >= bytes && native_legacy_surface_width(surface) == width &&
	    native_legacy_surface_height(surface) == height && native_legacy_surface_stride(surface) == stride &&
	    native_legacy_surface_format(surface) == 0x42475241 && native_legacy_surface_planes(surface) == 0;
	IOLog("disp: default surface %ux%u stride %llu: status %#x valid %u\n", width, height, stride, status, valid);
	if (!valid) {
		surface->release();
		return nullptr;
	}
	return surface;
}

uint64_t native_legacy_surface_allocation(OSObject *surface)
{
	IOMemoryDescriptor *memory = native_legacy_surface_descriptor(surface);
	return memory ? memory->getLength() : 0;
}

// ---- what the display may ask for and this board does not have (it declares them weak) --------------------------------------
int native_gpu_trace_enabled(void)
{
	return 0;
}

void native_gpu_trace_record(uint32_t, uint32_t, const uint64_t *, uint32_t)
{
}

// iceland w2-vsync: icegpu's fences (bsd/dev/hakios_iceland_gpu.c, the AGX client's calls): the last one submitted and the last one the
// GPU wrote back, same numbering. False while icegpu's API is down (no GPU, QEMU): the display then has no fences, as before.
bool native_adreno_fences(uint32_t *submitted, uint32_t *retired)
{
	if (!submitted || !retired || !hakios_iceland_gpu_agx_up()) {
		return false;
	}
	*submitted = hakios_iceland_gpu_agx_last();
	*retired = hakios_iceland_gpu_agx_retired();
	return true;
}

// iceland w2-direct: the direct path asks this one first; the same fences, the detail words left as the caller set them
bool native_adreno_fences_detail(uint32_t *submitted, uint32_t *retired, uint32_t *)
{
	return native_adreno_fences(submitted, retired);
}

// (native_ufs_dpu_map and native_ufs_dpu_state: bsd/dev/hakios_iceland_dpu.c, dpu-direct=1)

// ---- the board entry (IOKitBSDInit, right after IOBSD is published) -----------------------------------------------------------
void native_gop_display_probe(void)
{
	unsigned enabled = 0;
	if (!PE_parse_boot_argn("offline-legacy-gop", &enabled, sizeof(enabled)) || enabled != 1) {
		return;
	}
	thread_t thread = nullptr;
	if (kernel_thread_start(worker, nullptr, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	} else {
		gStage = -11;
	}
}
}

#endif /* XNU_TARGET_OS_OSX */
