// SPDX-License-Identifier: BSD-2-Clause-Patent
// CH2 item 2 (30 Nov 2026, owner "Go for 1, 2, 3"), boot-arg icewdt_apple=1 (default 0: nothing here runs; needs icewdt=1): the
// collection's own IOWatchdog -- the class com.apple.driver.AppleARMWatchdogTimer defines and watchdogd opens -- published
// with this board's watchdog behind it, so watchdogd finds its service instead of leaving at once ("exit: watchdogd status 0"
// on every run of ours: no IOWatchdog, monitoring disabled).
//
// The way is UniXNU-caihong 9977d5de package/PadWatchdog.cpp:21-149 (BSD-2-Clause-Patent, written here our way): a subclass of
// the original IOWatchdog (OriginalWatchdogABI.h, its methods bound to the unchanged collection by gen_bindings.py, as
// SoftwareAES's NativeAES is), IOPMUPrimary=1 on it (caihong: watchdogd traps on its IOPMUPrimary lookup after a successful
// IOWatchdog lookup) and IOPMUBootStage taken from an administrator's setProperties; attached to IOResources once the kext
// is loaded, its metaclass made late (Makefile.template NATIVE_LATE_FILES). Not a same-named class (pudding's alias patch is
// not taken) and no Apple binary changes: the kext is loaded as shipped and AppleARMWatchdogTimer itself never starts (it
// matches an Apple SoC's "wdt" node; this board has none). Sheng: no hardware watchdog behind watchdogd (its
// BootWatchdogPolicy.c can only disable the job).
//
// The hardware: enableWatchdog / extendWatchdog are a Gunyah watchdog ping while icewdt=1 has it armed (osfmk/arm64/
// psci_halt.c icewdt_apple: never past reset-after's deadline or a panic, as the heartbeat's own pings); disableWatchdog is
// counted only -- the kernel's own 10 s heartbeat keeps pinging, so a hung kernel is still reset 30 s later as without this.
// What it adds is Apple's own userspace monitoring (IOWatchdog's checkins and its "userspace watchdog timeout" panic): an
// owner-present line only. One line when it is published, and psci_halt.c's lines for the calls.
#include "OriginalWatchdogABI.h"
#include <IOKit/IOLib.h>
#include <IOKit/IOUserClient.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/OSKextLib.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>

extern kmod_info_t g_kernel_kmod_info;
extern "C" int icewdt_apple(int what);          // osfmk/arm64/psci_halt.c: 0 disable, 1 enable, 2 extend
extern "C" void iceland_watchdog_static_init(void) __asm__("__GLOBAL__sub_I_IcelandWatchdog.cpp");
extern "C" void iceland_watchdog_probe(void);
// 1 once IcelandWatchdog is published: IOService::waitQuietWithOptions (IOService.cpp) then never panics
// (watchdogd's userspace IOKit monitoring must never panic this port: run ch2son, 30 Nov)
extern "C" {volatile uint32_t iceland_watchdog_published;}

class IcelandWatchdog final : public IOWatchdog {
	OSDeclareDefaultStructors(IcelandWatchdog)

public:
	bool start(IOService *provider) override
	{
		return setProperty("IOPMUPrimary", 1ULL, 32) && IOWatchdog::start(provider, 0, 0);
	}
	IOReturn setProperties(OSObject *properties) override
	{
		OSDictionary *dictionary = OSDynamicCast(OSDictionary, properties);
		OSNumber *stage = dictionary && dictionary->getCount() == 1 ? OSDynamicCast(OSNumber, dictionary->getObject("IOPMUBootStage")) : nullptr;

		if (!stage) {
			return kIOReturnUnsupported;
		}
		if (stage->unsigned64BitValue() > 0xff) {
			return kIOReturnBadArgument;
		}
		if (IOUserClient::clientHasPrivilege(current_task(), kIOClientPrivilegeAdministrator) != kIOReturnSuccess) {
			return kIOReturnNotPrivileged;
		}
		return setProperty("IOPMUBootStage", stage->unsigned32BitValue(), 32) ? kIOReturnSuccess : kIOReturnNoMemory;
	}
	void enableWatchdog() override {(void)icewdt_apple(1);}
	void disableWatchdog() override {(void)icewdt_apple(0);}
	void extendWatchdog() override {(void)icewdt_apple(2);}
};

OSDefineMetaClassAndStructors(IcelandWatchdog, IOWatchdog)

namespace {

void
worker(void *, wait_result_t)
{
	int step = 1;
	void *handle = nullptr;
	IcelandWatchdog *watchdog = nullptr;
	IOService *parent = IOService::getResourceService();
	const OSReturn loaded = OSKextLoadKextWithIdentifier("com.apple.driver.AppleARMWatchdogTimer");

	if (loaded == kOSReturnSuccess || loaded == kOSKextReturnStartStopError) {
		step = 2;
		handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
	}
	if (handle) {
		step = 3;
		iceland_watchdog_static_init();
		if (!OSMetaClass::postModLoad(handle)) {
			step = 4;
			watchdog = OSDynamicCast(IcelandWatchdog, OSMetaClass::allocClassWithName("IcelandWatchdog"));
		}
	}
	if (watchdog && parent && watchdog->init() && watchdog->attach(parent)) {
		step = 5;
		if (watchdog->start(parent)) {
			// caihong's adapter (PadWatchdog.cpp:117) relies on the original start to register the service; only if
			// it did not is it registered here (never twice)
			if (!(watchdog->getState() & kIOServiceRegisteredState)) {
				watchdog->registerService();
			}
			iceland_watchdog_published = 1;
			step = 0;
		} else {
			watchdog->detach(parent);
		}
	}
	OSSafeReleaseNULL(watchdog);
	IOLog("icewdt: apple: IOWatchdog %s (%d)\n", step ? "NOT published" : "published, IOPMUPrimary 1", -step);
	thread_terminate(current_thread());
}

}  // namespace

// IOKitBSDInit (macOS), with SoftwareAES's probe: nothing unless icewdt_apple=1 and icewdt has the watchdog armed
// (FINAL1: icewdt=1, or the built-in icewdt=2 on a reset-after run; an install boot without reset-after publishes nothing)
extern "C" int icewdt_armed(void);              // osfmk/arm64/psci_halt.c
void
iceland_watchdog_probe(void)
{
	uint32_t on = 0;
	thread_t thread = nullptr;

	if (!PE_parse_boot_argn("icewdt_apple", &on, sizeof(on)) || on != 1) {
		return;
	}
	if (!icewdt_armed()) {
		IOLog("icewdt: apple: the watchdog is not armed: no IOWatchdog\n");
		return;
	}
	if (kernel_thread_start(worker, nullptr, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
