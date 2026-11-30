// SPDX-License-Identifier: BSD-2-Clause-Patent
// iceland disp-1: NativeSoftGpu, the registry accelerator for macOS 27's Metal discovery without a GPU driver: a QEMU and bring-up
// crutch only. It advertises a Metal plugin (MetalPluginName NativeSoftMetal, the NativeSoftMetal bundle in /Library/GPUBundles) and
// nothing else: no hardware, no user client, no memory. The real path stays the Adreno 840's AGXAccelerator (iokit/Kernel).
//
// From piano (lenzhang/UniXNU-xiaomipad8pro b9b3649) package/NativeSoftGpu/NativeSoftGpu.cpp (itself macOS-DroidVM 11ac316b
// overlay/kext/DroidVMGpuKext.cpp, BSD-2-Clause-Patent): an IOAccelerator on IOResources carrying MetalPluginName and
// MetalPluginClassName, every open refused, the MetalPluginName readers logged. piano links it as a kext against IOGraphicsFamily;
// here it is built in, and its class gets IOAccelerator as its superclass the way AGXAccelerator.cpp does (agx_base_find,
// agx_class_register): C++-derived from IOService (IOAccelerator is IOService's direct subclass of IOService's size with no
// operational overrides, UniXNU 9248bdac scripts/data/ioaccelerator-base-abi-26C5035r.json), its OSMetaClass made at run time with
// IOAccelerator's metaclass, found by name once IOGraphicsFamily is loaded, as its superclass.
//
// Why: WindowServer will not run without a Metal device ("No suitable Metal devices present after 30 seconds", runs/s7b/adm
// ADM-SERVICE.md). The plugin's device answers acceleratorPort 0, so SkyLight composites in software and Core Animation renders the
// display with its software renderer; the frames reach the screen through the display's CPU copy (iokit/Native/GopFramebuffer).
// piano soft-metal.md: this does not reach a visible login on macOS 27 (backdrop assertion, RenderBox); it does give WindowServer a
// display to swap into.
//
// Boot-arg soft-gpu=1 publishes it (off by default: never on a kit whose GPU publishes AGXAccelerator; Metal takes the first
// accelerator, SkyLight the first device's port). It refuses to run beside iceagx=1 or icegpu_metal=1. Lines start with "softgpu: ".
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOKitKeys.h>
#include <libkern/OSKextLib.h>
#include <libkern/OSAtomic.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSSymbol.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>

#if defined(XNU_TARGET_OS_OSX) && XNU_TARGET_OS_OSX

extern "C" void proc_selfname(char *buf, int size);
extern "C" void native_soft_gpu_probe(void);

static const char kSoftClassName[] = "NativeSoftAccelerator";
static const char kSoftBaseName[] = "IOAccelerator";
static const char kSoftBaseKext[] = "com.apple.iokit.IOGraphicsFamily";
static const char kSoftPluginName[] = "NativeSoftMetal";
static const char kSoftPluginClassName[] = "NativeSoftMetalDevice";

class NativeSoftAccelerator : public IOService
{
public:
	class MetaClass : public OSMetaClass
	{
public:
		MetaClass(const OSMetaClass *base);
		virtual OSObject *alloc() const APPLE_KEXT_OVERRIDE;
	};
	static MetaClass *gMeta;

	NativeSoftAccelerator(void);
	virtual const OSMetaClass *getMetaClass() const APPLE_KEXT_OVERRIDE;
	virtual bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
	using IOService::newUserClient;
	virtual IOReturn newUserClient(task_t owningTask, void *securityID, UInt32 type, OSDictionary *properties,
	    IOUserClient **handler) APPLE_KEXT_OVERRIDE;
	using IOService::copyProperty;
	virtual OSObject *copyProperty(const OSSymbol *key) const APPLE_KEXT_OVERRIDE;
	virtual OSObject *copyProperty(const OSString *key) const APPLE_KEXT_OVERRIDE;
	virtual OSObject *copyProperty(const char *key) const APPLE_KEXT_OVERRIDE;
protected:
	virtual ~NativeSoftAccelerator() APPLE_KEXT_OVERRIDE;
	_OS_ADD_OPERATOR_PROTO
};

NativeSoftAccelerator::MetaClass *NativeSoftAccelerator::gMeta;
static uint8_t soft_meta_storage[sizeof(NativeSoftAccelerator::MetaClass)]
__attribute__((aligned(alignof(NativeSoftAccelerator::MetaClass))));

NativeSoftAccelerator::MetaClass::MetaClass(const OSMetaClass *base) : OSMetaClass(kSoftClassName, base, sizeof(NativeSoftAccelerator))
{
}

OSObject *
NativeSoftAccelerator::MetaClass::alloc() const
{
	return new NativeSoftAccelerator;
}

NativeSoftAccelerator::NativeSoftAccelerator(void) : IOService(gMeta)
{
	gMeta->instanceConstructed();
}

NativeSoftAccelerator::~NativeSoftAccelerator()
{
}

const OSMetaClass *
NativeSoftAccelerator::getMetaClass() const
{
	return gMeta;
}

OSDefineOperatorMethods(NativeSoftAccelerator)

bool
NativeSoftAccelerator::start(IOService *provider)
{
	if (!IOService::start(provider)) {
		return false;
	}
	OSString *plugin = OSDynamicCast(OSString, getProperty("MetalPluginName"));
	registerService();
	IOLog("softgpu: Metal accelerator registered on %s (MetalPluginName %s, no GPU, no user client)\n", provider->getName(),
	    plugin ? plugin->getCStringNoCopy() : "missing");
	return true;
}

// Nothing to open: the plugin's device never asks (acceleratorPort 0). A client that tries anyway is named and refused.
IOReturn
NativeSoftAccelerator::newUserClient(task_t, void *, UInt32 type, OSDictionary *, IOUserClient **handler)
{
	static volatile SInt32 logged;
	if (handler) {
		*handler = nullptr;
	}
	if (OSIncrementAtomic(&logged) < 16) {
		char name[20] = {};
		proc_selfname(name, sizeof(name));
		IOLog("softgpu: %s opens the accelerator, type %#x: refused (no GPU)\n", name, (unsigned)type);
	}
	return kIOReturnUnsupported;
}

// Who looks for the plugin (Metal's discovery reads MetalPluginName in every process that asks for a device): the first readers.
static void
soft_note_read(const char *key)
{
	static volatile SInt32 logged;
	if (!key || strcmp(key, "MetalPluginName") || OSIncrementAtomic(&logged) >= 24) {
		return;
	}
	char name[20] = {};
	proc_selfname(name, sizeof(name));
	IOLog("softgpu: %s reads MetalPluginName\n", name);
}

OSObject *
NativeSoftAccelerator::copyProperty(const OSSymbol *key) const
{
	soft_note_read(key ? key->getCStringNoCopy() : nullptr);
	return IORegistryEntry::copyProperty(key);
}

OSObject *
NativeSoftAccelerator::copyProperty(const OSString *key) const
{
	soft_note_read(key ? key->getCStringNoCopy() : nullptr);
	return IORegistryEntry::copyProperty(key);
}

OSObject *
NativeSoftAccelerator::copyProperty(const char *key) const
{
	soft_note_read(key);
	return IORegistryEntry::copyProperty(key);
}

static bool
soft_set(OSDictionary *dictionary, const char *key, const char *value)
{
	const OSSymbol *v = OSSymbol::withCString(value);
	bool ok = v != nullptr && dictionary->setObject(key, v);
	OSSafeReleaseNULL(v);
	return ok;
}

// (iokit/Native/GopFramebuffer/NativeGopDisplayProbe.cpp: the late class waits until launchd runs, after the SystemOS mount)
extern "C" void native_wait_for_launchd(const char *who);

static void
soft_worker(void *, wait_result_t)
{
	native_wait_for_launchd("softgpu");
	const char *why = nullptr;
	const OSSymbol *name = OSSymbol::withCStringNoCopy(kSoftBaseName);
	const OSMetaClass *base = name ? OSMetaClass::getMetaClassWithName(name) : nullptr;
	if (name && !base) {
		OSReturn r = OSKextLoadKextWithIdentifier(kSoftBaseKext);
		base = OSMetaClass::getMetaClassWithName(name);
		IOLog("softgpu: %s loaded now (%#x): %s %s\n", kSoftBaseKext, r, kSoftBaseName, base ? "found" : "MISSING");
	}
	OSSafeReleaseNULL(name);
	OSDictionary *properties = nullptr;
	NativeSoftAccelerator *accelerator = nullptr;
	IOService *parent = IOService::getResourceService();
	do {
		if (!base) {
			why = "no IOAccelerator class";
			break;
		}
		// the shape AGXAccelerator checks too: IOService's direct subclass, IOService's size
		if (base->getSuperClass() != IOService::metaClass || base->getClassSize() != sizeof(IOService) ||
		    sizeof(NativeSoftAccelerator) != sizeof(IOService)) {
			why = "IOAccelerator is not IOService's direct subclass of IOService's size";
			break;
		}
		void *handle = OSMetaClass::preModLoad(kOSKextKernelIdentifier);
		if (!handle) {
			why = "preModLoad";
			break;
		}
		NativeSoftAccelerator::MetaClass *meta = ::new (soft_meta_storage) NativeSoftAccelerator::MetaClass(base);
		if (OSMetaClass::postModLoad(handle) != kOSReturnSuccess) {
			why = "postModLoad";
			break;
		}
		NativeSoftAccelerator::gMeta = meta;
		properties = OSDictionary::withCapacity(4);
		if (!properties || !soft_set(properties, "MetalPluginName", kSoftPluginName) ||
		    !soft_set(properties, "MetalPluginClassName", kSoftPluginClassName) ||
		    !soft_set(properties, kIOMatchCategoryKey, kSoftClassName)) {
			why = "properties";
			break;
		}
		accelerator = new NativeSoftAccelerator;
		if (!accelerator || !parent || !accelerator->init(properties)) {
			why = "init";
			break;
		}
		if (!accelerator->attach(parent)) {
			why = "attach";
			break;
		}
		if (!accelerator->start(parent)) {
			accelerator->detach(parent);
			why = "start";
			break;
		}
	} while (false);
	OSSafeReleaseNULL(properties);
	if (why) {
		OSSafeReleaseNULL(accelerator);
		IOLog("softgpu: not published (%s)\n", why);
	} else {
		OSDictionary *matching = IOService::serviceMatching(kSoftBaseName);
		IOService *found = matching ? IOService::waitForMatchingService(matching, 5 * NSEC_PER_SEC) : nullptr;
		IOLog("softgpu: IOServiceMatching(\"%s\") finds %s\n", kSoftBaseName,
		    found ? found->getMetaClass()->getClassName() : "nothing in 5 s");
		OSSafeReleaseNULL(found);
		OSSafeReleaseNULL(matching);
		accelerator->release();     // the registry holds it
	}
	thread_terminate(current_thread());
}

// the board entry (IOKitBSDInit, right after IOBSD is published, as piano's personality on IOResources matches)
void
native_soft_gpu_probe(void)
{
	uint32_t on = 0, agx = 0, metal = 0;
	if (!PE_parse_boot_argn("soft-gpu", &on, sizeof(on)) || on == 0) {
		return;
	}
	if ((PE_parse_boot_argn("iceagx", &agx, sizeof(agx)) && agx) ||
	    (PE_parse_boot_argn("icegpu_metal", &metal, sizeof(metal)) && metal)) {
		IOLog("softgpu: left out: the GPU's own accelerator is asked for (iceagx/icegpu_metal)\n");
		return;
	}
	thread_t thread = nullptr;
	if (kernel_thread_start(soft_worker, nullptr, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}

#endif /* XNU_TARGET_OS_OSX */
