/*
 * INST17R5 F3 / F-062 (16 Dec 2026), boot-arg icesyscfg=1 (built in by its code default; =0 on a line: no service, as before): the
 * read-only SysCfg service. macOS 27.3's MobileGestalt (MGCopyAnswer, asked by AppKit's accent colour in every new WebContent
 * process) waits for the IOService class AppleDiagnosticDataAccessReadOnly when it cannot read SysCfg itself, and WebContent's sandbox
 * denies syscfg-v2-data and AppleDiagnosticDataSysCfg (studentd logs the deny in every run): a 5 s wait before each Safari page.
 * This class completes that wait. Method (only): yzddmr6/onepluspad-2pro-macos PR 18, drivers/common/platform/DiagnosticDataReadOnly.cpp
 * (BSD-2-Clause-Patent): a service of that class on the /chosen nub, registered after it holds the property AppleDiagnosticDataSysCfg.
 * Ours: the service is made by the kernel (no loader change), on /chosen when it is an IOService, else on the platform. The data is
 * /chosen's syscfg-v2-data when the loader gave one, else a 24-byte 0xff PLACEHOLDER (the same kind of value opp's board file
 * carries; no value of any device, no serial, no colour: MobileGestalt reads "unset"). No user client, no flash device, nothing is
 * written: read only. Called by RedwoodBattery's first report (the same hook point as the AppleSMC stand-in), once.
 * Line "icesyscfg: ...".
 */
#if defined(XNU_TARGET_OS_OSX)
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IODeviceTreeSupport.h>
#include <libkern/c++/OSData.h>
#include <pexpert/pexpert.h>

class AppleDiagnosticDataAccessReadOnly : public IOService
{
	OSDeclareDefaultStructors(AppleDiagnosticDataAccessReadOnly);
};

OSDefineMetaClassAndStructors(AppleDiagnosticDataAccessReadOnly, IOService);

extern "C" void
hakios_iceland_syscfg_publish(void)
{
	static bool done;
	uint32_t w = 1;
	IOService *provider;
	IORegistryEntry *chosen;
	OSData *data = nullptr;
	AppleDiagnosticDataAccessReadOnly *service;
	bool placeholder = false;

	if (done) {
		return;
	}
	done = true;
	(void)PE_parse_boot_argn("icesyscfg", &w, sizeof(w));
	if (w == 0) {
		return;
	}
	chosen = IORegistryEntry::fromPath("/chosen", gIODTPlane);
	provider = OSDynamicCast(IOService, chosen);
	if (provider == nullptr) {
		provider = IOService::getPlatform();
	}
	if (provider == nullptr) {
		OSSafeReleaseNULL(chosen);
		return;
	}
	if (chosen != nullptr) {
		OSObject *source = chosen->copyProperty("syscfg-v2-data");

		data = OSDynamicCast(OSData, source);
		if (data != nullptr) {
			data->retain();
		}
		OSSafeReleaseNULL(source);
	}
	if (data == nullptr) {
		uint8_t ff[24];

		memset(ff, 0xff, sizeof(ff));
		data = OSData::withBytes(ff, sizeof(ff));
		placeholder = true;
	}
	service = OSTypeAlloc(AppleDiagnosticDataAccessReadOnly);
	if (data == nullptr || service == nullptr || !service->init() ||
	    !service->setProperty("AppleDiagnosticDataSysCfg", data)) {
		OSSafeReleaseNULL(service);
		OSSafeReleaseNULL(data);
		OSSafeReleaseNULL(chosen);
		return;
	}
	if (!service->attach(provider) || !service->start(provider)) {
		service->detach(provider);
		service->release();
		OSSafeReleaseNULL(data);
		OSSafeReleaseNULL(chosen);
		return;
	}
	service->registerService();
	IOLog("icesyscfg: AppleDiagnosticDataAccessReadOnly published on %s: %u bytes of %s (read only; no user client)\n",
	    provider->getName(), data->getLength(), placeholder ? "0xff placeholder" : "the loader's syscfg-v2-data");
	service->release();	/* the provider's attachment keeps it */
	data->release();
	OSSafeReleaseNULL(chosen);
}
#endif /* XNU_TARGET_OS_OSX */