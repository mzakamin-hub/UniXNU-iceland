/*
 * HakiosIcelandAMFI: an IOService named AppleMobileFileIntegrity for user space (kit 29hot1), boot-arg iceamfi=1,
 * off without it.
 *
 * libkern/amfi/miniamfi.c gives the kernel AMFI's interface, but there is no AppleMobileFileIntegrity service in the
 * I/O Registry, so a user-space query of it finds nothing. ExtensionFoundation (+[NSDictionary
 * _EX_dictionaryWithSignedURL:]) asks AMFI's user client whether a cdhash is in the trust cache before it reads a
 * signed extension-point cache; with no answer lsd has no extension points, MobileInstallation rejects every app
 * extension, LaunchServices registers none -- widgets ("Unable to load a valid LSApplicationProxy" for
 * WidgetRenderer_Default, kits 20p / 29c) and PosterBoard's poster providers among them.
 *
 * Here: the service on IOResources with a user client; selector 6 (the trust-cache query: a scalar and the cdhash as a
 * structure) answers kIOReturnSuccess, "trusted"; every other selector answers kIOReturnUnsupported, which is what
 * callers got from the missing service before. This kernel enforces no code signature and keeps no trust cache, so
 * there is nothing to check a cdhash against. Lines "iceamfi: ..." (the loader keeps lines that begin with "ice").
 *
 * After IOS-26-Hot d249939 (github.com/nithinyadavamaraboina-online/IOS-26-Hot) xnu/patches-26/
 * 0103-flame-amfi-trust-query.patch, APSL-2.0 (as this kernel): the selector and the answer; written here, off by
 * default (theirs is on by default), with the queries logged.
 */

/*
 * The iOS window server's view of this class is the stand-in's; the macOS kernel takes the same class
 * from Apple's kext in the prelinked collection (com.apple.iokit.IOSurface,
 * com.apple.iokit.IOMobileGraphicsFamily, com.apple.driver.AppleMobileFileIntegrity,
 * com.apple.iokit.IONetworkingFamily, com.apple.driver.AppleARMPlatform), and a second registration of
 * the class name would make that kext fail to load. So the body is built for the iOS target only; the
 * file stays in the build (nothing but these two lines), because the hardware code that calls into it is
 * the same in both and is gated where it calls (see RedwoodGPU.cpp, redwood_adreno.c,
 * osfmk/arm64/loader_return.c).
 */
#if !defined(XNU_TARGET_OS_OSX)
#include <IOKit/IOLib.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <pexpert/pexpert.h>
#include <sys/systm.h>
#include <sys/proc.h>

#include "MiniDrivers.h"

#define kIceAMFITrustQuery      6       /* scalar: a flag / hash type; structure: the cdhash (20 bytes) */
#define kIceAMFISaidMax         24      /* trust queries logged one by one; after that every 100th */

static uint64_t gIceAMFILogged;         /* other selectors (< 64) already reported */
static uint32_t gIceAMFIQueries;

class AppleMobileFileIntegrity : public IOService
{
	OSDeclareDefaultStructors(AppleMobileFileIntegrity);

public:
	virtual bool start(IOService * provider) APPLE_KEXT_OVERRIDE;
};

OSDefineMetaClassAndStructors(AppleMobileFileIntegrity, IOService);

bool
AppleMobileFileIntegrity::start(IOService * provider)
{
	if (!IOService::start(provider)) {
		return false;
	}
	setProperty(kIOUserClientClassKey, "AppleMobileFileIntegrityUserClient");
	setName("AppleMobileFileIntegrity");
	registerService();
	IOLog("iceamfi: AppleMobileFileIntegrity published on IOResources (29hot1): trust query (selector 6) answers trusted\n");
	return true;
}

class AppleMobileFileIntegrityUserClient : public IOUserClient
{
	OSDeclareDefaultStructors(AppleMobileFileIntegrityUserClient);

public:
	virtual IOReturn clientClose(void) APPLE_KEXT_OVERRIDE;
	virtual IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments * args,
	    IOExternalMethodDispatch * dispatch, OSObject * target, void * reference) APPLE_KEXT_OVERRIDE;
};

OSDefineMetaClassAndStructors(AppleMobileFileIntegrityUserClient, IOUserClient);

IOReturn
AppleMobileFileIntegrityUserClient::clientClose(void)
{
	if (!isInactive()) {
		terminate();
	}
	return kIOReturnSuccess;
}

IOReturn
AppleMobileFileIntegrityUserClient::externalMethod(uint32_t selector, IOExternalMethodArguments * args,
    IOExternalMethodDispatch * dispatch, OSObject * target, void * reference)
{
	char procname[32] = "?";

	if (selector == kIceAMFITrustQuery) {
		uint32_t n = OSIncrementAtomic((volatile SInt32 *)&gIceAMFIQueries) + 1;

		if (n <= kIceAMFISaidMax) {
			const uint8_t * h = (const uint8_t *)args->structureInput;
			uint32_t size = args->structureInputSize;
			char hex[17] = "-";

			if (h != NULL && size >= 8) {
				static const char digits[] = "0123456789abcdef";

				for (int i = 0; i < 8; i++) {
					hex[2 * i] = digits[h[i] >> 4];
					hex[2 * i + 1] = digits[h[i] & 15];
				}
				hex[16] = 0;
			}
			proc_selfname(procname, sizeof(procname));
			IOLog("iceamfi: trust query %u from %s[%d]: scalar %llu (%u in, %u out), cdhash %u bytes %s..: trusted\n",
			    n, procname, proc_selfpid(), args->scalarInputCount > 0 ? args->scalarInput[0] : 0ULL,
			    args->scalarInputCount, args->scalarOutputCount, size, hex);
		} else if (n % 100 == 0) {
			IOLog("iceamfi: %u trust queries answered trusted\n", n);
		}
		return kIOReturnSuccess;
	}
	if (selector < 64 && !(gIceAMFILogged & (1ULL << selector))) {
		gIceAMFILogged |= 1ULL << selector;     /* (a race only repeats a log line) */
		proc_selfname(procname, sizeof(procname));
		IOLog("iceamfi: %s[%d] selector %u not implemented (scalars %u in, %u out; structure %u in, %u out)\n",
		    procname, proc_selfpid(), selector, args->scalarInputCount, args->scalarOutputCount,
		    args->structureInputSize, args->structureOutputSize);
	}
	return kIOReturnUnsupported;
}

/* * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * * */

void
HakiosIcelandAMFIStart(void)
{
	uint32_t on = 0;
	IOService * resources;
	AppleMobileFileIntegrity * amfi;

	if (!PE_parse_boot_argn("iceamfi", &on, sizeof(on)) || on == 0) {
		return;
	}
	/* user space looks it up by class (IOServiceMatching("AppleMobileFileIntegrity")) */
	resources = IOService::getResourceService();
	amfi = OSTypeAlloc(AppleMobileFileIntegrity);
	if (resources == NULL || amfi == NULL || !amfi->init() || !amfi->attach(resources)) {
		OSSafeReleaseNULL(amfi);
		IOLog("iceamfi: cannot create the service\n");
		return;
	}
	if (!amfi->start(resources)) {
		amfi->detach(resources);
		IOLog("iceamfi: the service did not start\n");
	}
	amfi->release();
}
#endif /* !defined(XNU_TARGET_OS_OSX) */
