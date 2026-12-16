/*
 * iceland (harvest kit 18, boot-arg icebl_ui=1, needs icebl>=2): iPadOS's brightness requests to the Pad's backlight.
 *
 * CoreBrightness (backboardd) looks for IOServiceMatching("AppleARMBacklight") with the property
 * "backlight-control" = true, reads "IODisplayParameters" and sets its level with IORegistryEntrySetCFProperties:
 * "brightness" 0..65536 at the top level of the dictionary (the other keys it writes are copies or 0), and a fade time
 * "FadePeriod" (seconds, 16.16) in the same dictionary. Found by ShueiTsuki/data-a-live (patches 0137/0138 and 0263,
 * same SoC, iOS 16); taken here as the method, not their code. The level is mapped as theirs: level = max * f^2 / 65536^2
 * (perceptual), max = 3542 (icebl_max's default, stock's manual range), at least 1 for any f > 0; a fade steps every
 * 32 ms (at most 10 s). The writes are the ones icebl=2 already makes (two KTZ8869 over hand-driven I2C:
 * hakios_iceland_backlight_set); without icebl>=2 every request is logged and refused (ENODEV).
 *
 * Lines "icebl: ui ..." (the first 40 requests, then one in 50): the keys asked for, the level set.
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
 *
 * w3-keys: macOS has its own half at the end of this file (IcelandBacklight, which answers as Apple's class instead
 * of registering the name a second time).
 */
#if !defined(XNU_TARGET_OS_OSX)
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSCollectionIterator.h>
#include <libkern/c++/OSSymbol.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include "MiniDrivers.h"

extern "C" {
int hakios_iceland_backlight_set(uint32_t level);
uint32_t hakios_iceland_backlight_level(void);
}

#define BLUI_MAX        3542u
#define BLUI_FULL       65536u

class AppleARMBacklight : public IOService
{
	OSDeclareDefaultStructors(AppleARMBacklight);
public:
	virtual IOReturn setProperties(OSObject *properties) APPLE_KEXT_OVERRIDE;
	void publish(uint32_t value);
};

OSDefineMetaClassAndStructors(AppleARMBacklight, IOService);

static IOLock *blui_lock;
static uint32_t blui_target, blui_level, blui_fade_ms, blui_seq, blui_requests;
static thread_t blui_thread;
static AppleARMBacklight *blui_service;

/* 0..65536 for a backlight level (the inverse of blui_map) */
static uint32_t
blui_value(uint32_t now)
{
	uint32_t value = BLUI_FULL;

	if (now != 0 && now <= BLUI_MAX) {
		uint64_t want = (uint64_t)now * BLUI_FULL * BLUI_FULL / BLUI_MAX, x = BLUI_FULL;
		for (int i = 0; i < 30; i++) {
			x = (x + want / x) / 2;
		}
		value = (uint32_t)x;
	}
	return value;
}

static uint32_t
blui_map(uint32_t value)
{
	uint64_t f = value > BLUI_FULL ? BLUI_FULL : value;
	uint64_t level = (uint64_t)BLUI_MAX * f * f / ((uint64_t)BLUI_FULL * BLUI_FULL);

	return value != 0 && level == 0 ? 1 : (uint32_t)level;
}

static void
blui_run(void *parameter, wait_result_t result)
{
	(void)parameter;
	(void)result;
	uint32_t done = 0;

	/* the backlight driver finds its ICs later than this service starts (18i: 26 s vs 56 s): publish the real level */
	for (int i = 0; i < 240 && blui_service != NULL; i++) {
		uint32_t now = hakios_iceland_backlight_level();
		if (now != 0) {
			if (blui_seq == 0) {
				blui_service->publish(blui_value(now));
				IOLog("icebl: ui: level found %u published as brightness %u/65536\n", now, blui_value(now));
			}
			break;
		}
		IOSleep(500);
	}
	for (;;) {
		uint32_t seq, target, from, fade;
		bool superseded = false;

		IOLockLock(blui_lock);
		while (blui_seq == done) {
			IOLockSleep(blui_lock, &blui_seq, THREAD_UNINT);
		}
		seq = blui_seq;
		target = blui_target;
		fade = blui_fade_ms;
		IOLockUnlock(blui_lock);
		from = hakios_iceland_backlight_level();        /* where the backlight is now */

		uint32_t steps = fade / 32;
		for (uint32_t s = 1; s < steps; s++) {
			uint32_t level = (uint32_t)((int64_t)from + ((int64_t)target - (int64_t)from) * (int64_t)s / (int64_t)steps);
			(void)hakios_iceland_backlight_set(level);
			IOSleep(32);
			if (__atomic_load_n(&blui_seq, __ATOMIC_ACQUIRE) != seq) {
				superseded = true;              /* a newer request: start again from here */
				break;
			}
		}
		if (!superseded) {
			int error = hakios_iceland_backlight_set(target);
			if (error != 0) {
				IOLog("icebl: ui: level %u refused (%d)\n", target, error);
			}
			blui_level = target;
			done = seq;
		}
	}
}

void
AppleARMBacklight::publish(uint32_t value)
{
	OSDictionary *params = OSDictionary::withCapacity(2);
	OSDictionary *brightness = OSDictionary::withCapacity(3);
	OSDictionary *nits = OSDictionary::withCapacity(3);
	OSNumber *n;

	if (params == NULL || brightness == NULL || nits == NULL) {
		OSSafeReleaseNULL(params);
		OSSafeReleaseNULL(brightness);
		OSSafeReleaseNULL(nits);
		return;
	}
#define PUT(dict, key, v) do { n = OSNumber::withNumber((unsigned long long)(v), 32); if (n) { dict->setObject(key, n); n->release(); } } while (0)
	PUT(brightness, "min", 0);
	PUT(brightness, "max", BLUI_FULL);
	PUT(brightness, "value", value);
	PUT(nits, "min", 2u << 16);
	PUT(nits, "max", 500u << 16);
	PUT(nits, "value", (uint32_t)((uint64_t)(500u << 16) * value / BLUI_FULL));
	params->setObject("brightness", brightness);
	params->setObject("brightness-nits", nits);
	setProperty("IODisplayParameters", params);
#undef PUT
	setProperty("user-accessible-max-nits", 500ULL, 32);
	setProperty("edr-max-nits", 500ULL, 32);
	params->release();
	brightness->release();
	nits->release();
}

IOReturn
AppleARMBacklight::setProperties(OSObject *properties)
{
	OSDictionary *dict = OSDynamicCast(OSDictionary, properties);
	OSNumber *value, *fade;
	char keys[200] = "";
	uint32_t n = __atomic_fetch_add(&blui_requests, 1, __ATOMIC_RELAXED);
	bool say = n < 40 || n % 50 == 0;

	if (dict == NULL) {
		return kIOReturnBadArgument;
	}
	if (say) {
		OSCollectionIterator *it = OSCollectionIterator::withCollection(dict);
		OSSymbol *key;

		while (it != NULL && (key = OSDynamicCast(OSSymbol, it->getNextObject())) != NULL) {
			strlcat(keys, key->getCStringNoCopy(), sizeof(keys));
			strlcat(keys, " ", sizeof(keys));
		}
		OSSafeReleaseNULL(it);
	}
	value = OSDynamicCast(OSNumber, dict->getObject("brightness"));
	if (value == NULL) {
		if (say) {
			IOLog("icebl: ui: request %u: keys %s(no brightness)\n", n, keys);
		}
		return kIOReturnSuccess;
	}
	fade = OSDynamicCast(OSNumber, dict->getObject("FadePeriod"));
	uint32_t f = value->unsigned32BitValue(), level = blui_map(f);
	uint32_t fade_ms = fade != NULL ? (uint32_t)(((uint64_t)fade->unsigned32BitValue() * 1000) >> 16) : 0;

	if (fade_ms > 10000) {
		fade_ms = 10000;
	}
	if (say) {
		IOLog("icebl: ui: request %u: keys %sbrightness %u/65536 fade %u ms -> level %u\n", n, keys, f, fade_ms, level);
	}
	IOLockLock(blui_lock);
	blui_target = level;
	blui_fade_ms = fade_ms;
	__atomic_fetch_add(&blui_seq, 1, __ATOMIC_RELEASE);
	IOLockWakeup(blui_lock, &blui_seq, false);
	IOLockUnlock(blui_lock);
	publish(f);
	return kIOReturnSuccess;
}

void
HakiosIcelandBacklightUIStart(IOService *provider)
{
	int on = 0;
	AppleARMBacklight *bl;
	uint32_t now;

	if (!PE_parse_boot_argn("icebl_ui", &on, sizeof(on)) || on == 0) {
		return;
	}
	blui_lock = IOLockAlloc();
	now = hakios_iceland_backlight_level();
	blui_level = blui_target = now;
	bl = OSTypeAlloc(AppleARMBacklight);
	if (blui_lock == NULL || bl == NULL || !bl->init() || !bl->attach(provider)) {
		IOLog("icebl: ui: the service could not be made\n");
		OSSafeReleaseNULL(bl);
		return;
	}
	bl->setProperty("backlight-control", true);
	/*
	 * 26b (31 Oct): CoreBrightness crashed backboardd (SIGSEGV, 18i / 24m) in _DisplaySliderToLogicalBrightnessInternal
	 * (+0x169924: ldr s0, [Display+0x48] with Display+0x48 NULL; its own NULL check jumps to the same load), called by
	 * _DisplayCreateWithCapabilitiesAndID. Display+0x48 / +0x40 are the slider's nits table and its length, read by
	 * -[CBBacklightNode copyMarketingTable] through CBIORegistryParser loadIOFixedArray: from the backlight service's
	 * "backlight-marketing-table" (16.16 fixed-point nits, a data property). This stand-in had none. Published here: 17
	 * points from 2 to 500 nits, geometric (nits = 2 * 250^(i/16)), the panel's range as IODisplayParameters says.
	 */
	{
		static const uint32_t marketing[17] = {
			0x20000, 0x2d301, 0x3fcf8, 0x5a1bb, 0x7f3e5, 0xb3aec, 0xfdbbc, 0x1664d3, 0x1f9f6e, 0x2ca7b6, 0x3f0eef,
			0x590bbe, 0x7dbe4c, 0xb19086, 0xfabe04, 0x16213ee, 0x1f40000,
		};
		OSData *table = OSData::withBytes(marketing, sizeof(marketing));
		if (table != NULL) {
			bl->setProperty("backlight-marketing-table", table);
			table->release();
		}
	}
	/* the level found, as 0..65536 (the backlight driver may not be ready yet: then full, corrected by the thread) */
	bl->publish(blui_value(now));
	bl->retain();
	blui_service = bl;
	if (kernel_thread_start(blui_run, NULL, &blui_thread) == KERN_SUCCESS) {
		thread_deallocate(blui_thread);
	}
	bl->registerService();
	IOLog("icebl: ui: AppleARMBacklight up (backlight-control, IODisplayParameters), level found %u\n", now);
	bl->release();
}
#else /* XNU_TARGET_OS_OSX */
/*
 * w3-keys, macOS 27.3 (boot-arg icebl_ui=1, default off; the writes need icebl>=2): a backlight service for macOS's own
 * brightness control (corebrightnessd; Control Center's slider and the brightness keys go through it).
 *
 * What macOS 27.3 has (read from the 26C5035r collection's names and our tablet logs; nothing of Apple's is in this file):
 *   - the kernel collection's com.apple.driver.AppleARMPlatform carries Apple's AppleARMBacklight (its setProperties,
 *     slider / nits / milliamp conversions, "IODisplayParameters", "BrightnessMilliNits", "IOMFBBrightnessLevel"): the
 *     backlight of a built-in panel is that IOService, as on iPadOS, and corebrightnessd runs on the tablet (w2-login-2:
 *     pid 101). CoreBrightness there is the same generation as iPadOS 27's (2300.60).
 *   - WindowServer's IOMobileFramebuffer selectors 78 / 79 (refused today) are not it: their first scalar is a block number
 *     (0x33, 0x34, 0x6c with 64 / 656 / 76 bytes), WindowServer's own calls, and corebrightnessd never appears on that
 *     user client (merge1-1's uc-trace).
 * So the route is UniXNU-sheng's for the same CoreBrightness on iPadOS 27 (package/AppleARMBacklight.cpp at 6880068,
 * BSD-2-Clause-Patent, docs/drivers/sheng-backlight.md; the method and the property list, written here for icebl): a
 * service of our own class whose getMetaClass answers Apple's AppleARMBacklight metaclass once that is registered, so
 * IOServiceMatching("AppleARMBacklight"), IOObjectConformsTo and the sandbox's class walk all take it, with
 * "backlight-control" and the ranges CoreBrightness reads:
 *   IODisplayParameters { brightness {min 0, max 65536, value}, BrightnessMilliNits {min, max, value} },
 *   backlight-marketing-table (17 points, 16.16 nits), LmaxProduct (4 bytes 16.16), LmidProduct, LminProduct,
 *   backlight-calibration-parameters { lMin/lMid/lMax Product and Panel, 16.16 nits }.
 * It takes "brightness-nits" (signed 16.16; 0 or less = the backlight off) and "brightness" (0..65536, with or without
 * FadePeriod); other keys succeed with no effect. The range 2 .. 500 nits is nominal (the panel is not measured): 500 nits
 * stands for level 3542, the level is linear in nits.
 *
 * install65, icebl_native=1 (built in with icebl_ui=1; both need icebl>=2): UniXNU PR #319 (dec0ac6a) and UniXNU-sheng
 * PR #146 (aef0a0e3) found on the same 26C5035r that corebrightnessd takes VMBLControl (mode 3, every brightness dropped)
 * because MobileGestalt's IsVirtualDevice reads kern.hv_vmm_present, which the loader's vmm-present makes 1; told 0 it takes
 * BLControl (mode 1) and drives AppleARMBacklight. Written here for our service (no code of theirs): (a) corebrightnessd
 * alone is told 0 (hakios_iceland_bl_no_vmm, from bsd/kern/hvg_sysctl.c, the first 4 reads logged); (b) the service
 * carries force-brightness-control <01> (one byte of OSData: BrightnessControl's BCAppleBacklightBrtControl reads it into
 * its override and otherwise refuses direct brightness-nits writes); (c) when the sandbox refuses a setProperties on THIS
 * service from WindowServer or corebrightnessd, the refusal is granted (HakiosIcelandBacklightGrant, from
 * IOUserClient.cpp; sheng's NativeSandboxGrantProcess list, as a function of ours): the refusal is computed first, so
 * the log says whether the grant was needed at all. Nothing else is granted, no other process is told 0.
 * Lines "icebl: native: ...". With icebl_ui=1 but no level from the backlight driver (icebl>=2 not on the line or no IC
 * answered) the service is not published at all, so corebrightnessd never meets a backlight that cannot change.
 *
 * NOT PROVEN on macOS: piano (613a209 docs/drivers/backlight.md §5) records that its display is published as an external
 * one, for which macOS shows no brightness control, and that sheng's int-236 froze the screen when backlight-control was
 * published without the conformance (QuartzCore waits for CoreBrightness's libEDR server). Here both are published
 * together or neither. Whether corebrightnessd takes the service for this display is what a run with icebl_ui=1 shows:
 * every request is logged with the process that made it (the first 40, then one in 50).
 */
#include <IOKit/IOService.h>
#include <IOKit/IOLib.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSCollectionIterator.h>
#include <libkern/c++/OSSymbol.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include "MiniDrivers.h"

extern "C" {
int hakios_iceland_backlight_set(uint32_t level);
uint32_t hakios_iceland_backlight_level(void);
void native_wait_for_launchd(const char *who);          /* iokit/Native/GopFramebuffer/NativeGopDisplayProbe.cpp */
void proc_selfname(char *, int);
int proc_selfpid(void);
int hakios_iceland_bl_no_vmm(void);                     /* install65: bsd/kern/hvg_sysctl.c */
}

#define BLM_MAX_LEVEL   3542u
#define BLM_FULL        65536u
#define BLM_MIN_NITS    2u
#define BLM_MID_NITS    140u
#define BLM_MAX_NITS    500u

class IcelandBacklight : public IOService
{
	OSDeclareDefaultStructors(IcelandBacklight);
public:
	virtual IOReturn setProperties(OSObject *properties) APPLE_KEXT_OVERRIDE;
	void publish(uint32_t level);
};

static const OSMetaClass *blm_apple_class;      /* AppleARMBacklight's, once registered */
static volatile bool blm_answer;                /* getMetaClass answers it from here on */
static IcelandBacklight *blm_service;
static uint32_t blm_requests, blm_sets;
static uint32_t blm_vmm_told, blm_grants;      /* install65: the lines said (4 and 8 at most) */

/* install65: icebl_native=1 with icebl_ui=1 and icebl>=2 (each from the line or the built-in words) */
static bool
blm_native_on(void)
{
	int native = 0, ui = 0, bl = 0;

	return PE_parse_boot_argn("icebl_native", &native, sizeof(native)) && native == 1 &&
	       PE_parse_boot_argn("icebl_ui", &ui, sizeof(ui)) && ui == 1 &&
	       PE_parse_boot_argn("icebl", &bl, sizeof(bl)) && bl >= 2;
}

/* install65: kern.hv_vmm_present's answer for this caller: 1 = tell it 0 (corebrightnessd alone) */
int
hakios_iceland_bl_no_vmm(void)
{
	char who[20] = "";

	proc_selfname(who, sizeof(who));
	if (strcmp(who, "corebrightnessd") != 0 || !blm_native_on()) {
		return 0;
	}
	if (__atomic_fetch_add(&blm_vmm_told, 1, __ATOMIC_RELAXED) < 4) {
		IOLog("icebl: native: kern.hv_vmm_present read by corebrightnessd[%d]: told 0 (BLControl; the backlight service %s)\n",
		    proc_selfpid(), __atomic_load_n(&blm_answer, __ATOMIC_ACQUIRE) ? "is up" : "is not published yet");
	}
	return 1;
}

/* install65: the sandbox refused (refusal) a setProperties on entry; true = granted (our service, WindowServer / corebrightnessd) */
extern "C" bool HakiosIcelandBacklightGrant(IORegistryEntry *entry, int refusal);
extern "C" bool
HakiosIcelandBacklightGrant(IORegistryEntry *entry, int refusal)
{
	char who[20] = "";
	bool granted;
	uint32_t n;

	if (entry == NULL || entry != (IORegistryEntry *)blm_service || !__atomic_load_n(&blm_answer, __ATOMIC_ACQUIRE) ||
	    !blm_native_on()) {
		return false;
	}
	proc_selfname(who, sizeof(who));
	granted = strcmp(who, "WindowServer") == 0 || strcmp(who, "corebrightnessd") == 0;
	n = __atomic_fetch_add(&blm_grants, 1, __ATOMIC_RELAXED);
	if (n < 8 || n % 100 == 0) {
		IOLog("icebl: native: the sandbox refused setProperties on the backlight from %s[%d] (%d): %s (%u so far)\n", who,
		    proc_selfpid(), refusal, granted ? "GRANTED (icebl_native=1)" : "left refused", n + 1);
	}
	return granted;
}

/* OSDefineMetaClassAndStructors(IcelandBacklight, IOService), with getMetaClass as described above */
IcelandBacklight::MetaClass IcelandBacklight::gMetaClass;
const OSMetaClass * const IcelandBacklight::metaClass = &IcelandBacklight::gMetaClass;
const OSMetaClass * const IcelandBacklight::superClass = &IOService::gMetaClass;
IcelandBacklight::IcelandBacklight(const OSMetaClass *meta) : IOService(meta)
{
}
IcelandBacklight::~IcelandBacklight()
{
}
const OSMetaClass *
IcelandBacklight::getMetaClass() const
{
	return __atomic_load_n(&blm_answer, __ATOMIC_ACQUIRE) && blm_apple_class != NULL ? blm_apple_class : &gMetaClass;
}
OSMetaClassConstructorInit(IcelandBacklight, IOService, )
OSDefineDefaultStructors(IcelandBacklight, IOService)

static uint32_t
blm_level_to_millinits(uint32_t level)
{
	return (uint32_t)((uint64_t)(level > BLM_MAX_LEVEL ? BLM_MAX_LEVEL : level) * BLM_MAX_NITS * 1000 / BLM_MAX_LEVEL);
}

/* 16.16 nits to a level: linear, at least 1 for any light at all */
static uint32_t
blm_nits_to_level(int32_t nits16)
{
	uint64_t level;

	if (nits16 <= 0) {
		return 0;
	}
	level = (uint64_t)nits16 * BLM_MAX_LEVEL / ((uint64_t)BLM_MAX_NITS << 16);
	return level == 0 ? 1 : level > BLM_MAX_LEVEL ? BLM_MAX_LEVEL : (uint32_t)level;
}

static void
blm_put(OSDictionary *dict, const char *key, uint64_t value)
{
	OSNumber *n = OSNumber::withNumber(value, 32);

	if (n != NULL) {
		dict->setObject(key, n);
		n->release();
	}
}

void
IcelandBacklight::publish(uint32_t level)
{
	OSDictionary *params = OSDictionary::withCapacity(2);
	OSDictionary *brightness = OSDictionary::withCapacity(3);
	OSDictionary *millinits = OSDictionary::withCapacity(3);

	if (params != NULL && brightness != NULL && millinits != NULL) {
		blm_put(brightness, "min", 0);
		blm_put(brightness, "max", BLM_FULL);
		blm_put(brightness, "value", (uint64_t)(level > BLM_MAX_LEVEL ? BLM_MAX_LEVEL : level) * BLM_FULL / BLM_MAX_LEVEL);
		blm_put(millinits, "min", BLM_MIN_NITS * 1000);
		blm_put(millinits, "max", BLM_MAX_NITS * 1000);
		blm_put(millinits, "value", blm_level_to_millinits(level));
		params->setObject("brightness", brightness);
		params->setObject("BrightnessMilliNits", millinits);
		setProperty("IODisplayParameters", params);
	}
	OSSafeReleaseNULL(params);
	OSSafeReleaseNULL(brightness);
	OSSafeReleaseNULL(millinits);
}

IOReturn
IcelandBacklight::setProperties(OSObject *properties)
{
	OSDictionary *dict = OSDynamicCast(OSDictionary, properties);
	uint32_t n = __atomic_fetch_add(&blm_requests, 1, __ATOMIC_RELAXED);
	bool say = n < 40 || n % 50 == 0;
	char keys[160] = "", who[20] = "";
	OSNumber *nits, *value;
	uint32_t level;
	int error;

	if (dict == NULL) {
		return kIOReturnBadArgument;
	}
	proc_selfname(who, sizeof(who));
	if (say) {
		OSCollectionIterator *it = OSCollectionIterator::withCollection(dict);
		OSSymbol *key;

		while (it != NULL && (key = OSDynamicCast(OSSymbol, it->getNextObject())) != NULL) {
			strlcat(keys, key->getCStringNoCopy(), sizeof(keys));
			strlcat(keys, " ", sizeof(keys));
		}
		OSSafeReleaseNULL(it);
	}
	nits = OSDynamicCast(OSNumber, dict->getObject("brightness-nits"));
	value = OSDynamicCast(OSNumber, dict->getObject("brightness"));
	if (nits != NULL) {
		level = blm_nits_to_level((int32_t)nits->unsigned32BitValue());
	} else if (value != NULL) {
		uint32_t f = value->unsigned32BitValue();

		f = f > BLM_FULL ? BLM_FULL : f;
		level = (uint32_t)((uint64_t)f * BLM_MAX_LEVEL / BLM_FULL);
		level = f != 0 && level == 0 ? 1 : level;
	} else {
		if (say) {
			IOLog("icebl: ui: request %u from %s: keys %s(no brightness: accepted, nothing done)\n", n, who, keys);
		}
		return kIOReturnSuccess;
	}
	error = hakios_iceland_backlight_set(level);
	__atomic_fetch_add(&blm_sets, 1, __ATOMIC_RELAXED);
	if (say) {
		IOLog("icebl: ui: request %u from %s: keys %s%s %#x -> level %u (%d)\n", n, who, keys,
		    nits != NULL ? "brightness-nits" : "brightness", nits != NULL ? nits->unsigned32BitValue() : value->unsigned32BitValue(),
		    level, error);
	}
	publish(level);
	return kIOReturnSuccess;
}

static void
blm_run(void *parameter, wait_result_t result)
{
	IOService *provider = (IOService *)parameter;
	const OSSymbol *name = OSSymbol::withCString("AppleARMBacklight");
	IcelandBacklight *bl;
	uint32_t now = 0, waited;

	(void)result;
	native_wait_for_launchd("icebl: ui");
	/* Apple's class is registered when its kext starts; the backlight driver finds its ICs about then too */
	for (waited = 0; waited < 120; waited++) {
		blm_apple_class = name != NULL ? OSMetaClass::getMetaClassWithName(name) : NULL;
		now = hakios_iceland_backlight_level();
		if (blm_apple_class != NULL && now != 0) {
			break;
		}
		IOSleep(500);
	}
	OSSafeReleaseNULL(name);
	if (blm_apple_class == NULL) {
		IOLog("icebl: ui: no AppleARMBacklight class is registered after %u ms: nothing published\n", waited * 500);
		thread_terminate(current_thread());
		return;
	}
	if (now == 0) {         /* install65: no backlight that cannot change (icebl>=2 not given, or no IC answered) */
		IOLog("icebl: ui: the backlight driver has no level after %u ms (icebl>=2 not on, or no IC): nothing published\n",
		    waited * 500);
		thread_terminate(current_thread());
		return;
	}
	bl = OSTypeAlloc(IcelandBacklight);
	if (bl == NULL || !bl->init() || !bl->attach(provider)) {
		IOLog("icebl: ui: the service could not be made\n");
		OSSafeReleaseNULL(bl);
		thread_terminate(current_thread());
		return;
	}
	{
		/* 17 points from 2 to 500 nits, geometric (2 * 250^(i/16)), 16.16: the slider's table (as the iPadOS half) */
		static const uint32_t marketing[17] = {
			0x20000, 0x2d301, 0x3fcf8, 0x5a1bb, 0x7f3e5, 0xb3aec, 0xfdbbc, 0x1664d3, 0x1f9f6e, 0x2ca7b6, 0x3f0eef,
			0x590bbe, 0x7dbe4c, 0xb19086, 0xfabe04, 0x16213ee, 0x1f40000,
		};
		const uint32_t lmax = BLM_MAX_NITS << 16;
		OSData *table = OSData::withBytes(marketing, sizeof(marketing));
		OSData *lmaxData = OSData::withBytes(&lmax, sizeof(lmax));
		OSDictionary *calibration = OSDictionary::withCapacity(6);

		if (table != NULL) {
			bl->setProperty("backlight-marketing-table", table);
		}
		if (lmaxData != NULL) {
			bl->setProperty("LmaxProduct", lmaxData);
		}
		bl->setProperty("LmidProduct", (unsigned long long)BLM_MID_NITS, 32);
		bl->setProperty("LminProduct", (unsigned long long)BLM_MIN_NITS, 32);
		if (calibration != NULL) {
			blm_put(calibration, "lMinProduct", BLM_MIN_NITS << 16);
			blm_put(calibration, "lMidProduct", BLM_MID_NITS << 16);
			blm_put(calibration, "lMaxProduct", BLM_MAX_NITS << 16);
			blm_put(calibration, "lMinPanel", BLM_MIN_NITS << 16);
			blm_put(calibration, "lMidPanel", BLM_MID_NITS << 16);
			blm_put(calibration, "lMaxPanel", BLM_MAX_NITS << 16);
			bl->setProperty("backlight-calibration-parameters", calibration);
		}
		OSSafeReleaseNULL(table);
		OSSafeReleaseNULL(lmaxData);
		OSSafeReleaseNULL(calibration);
	}
	if (blm_native_on()) {  /* install65: BrightnessControl's override byte (UniXNU-sheng PR #146), before the service is seen */
		const uint8_t force = 1;
		OSData *forceData = OSData::withBytes(&force, sizeof(force));

		if (forceData != NULL) {
			bl->setProperty("force-brightness-control", forceData);
			forceData->release();
		}
	}
	bl->publish(now != 0 ? now : 1417);
	blm_service = bl;                               /* held for the life of the system */
	/* the conformance and backlight-control together, or neither (sheng int-236) */
	__atomic_store_n(&blm_answer, true, __ATOMIC_RELEASE);
	bl->setProperty("backlight-control", true);
	bl->registerService();
	IOLog("icebl: ui: IcelandBacklight published as %s (of %s) with backlight-control, %u ms after launchd; level %u = %u "
	    "millinits of %u..%u\n", bl->getMetaClass()->getClassName(),
	    blm_apple_class->getKmodName() != NULL ? blm_apple_class->getKmodName()->getCStringNoCopy() : "?", waited * 500, now,
	    blm_level_to_millinits(now), BLM_MIN_NITS * 1000, BLM_MAX_NITS * 1000);
	/*
	 * S16-K1 C1-10 (SURV14 C1, IMPROVES S11-041), boot-arg icebl_edr (code default 1, =0 off): the libEDR census. CoreBrightness starts
	 * EDRServer (the com.apple.libEDR service) only when the backlight service conforms to AppleARMBacklight; if not, the clients of
	 * libEDR block in mach_msg for the 5000 ms send timeout (UniXNU-pudding 6571dfc docs/BRINGUP_STATUS.md, same SoC: backboardd blocked
	 * in libEDR, 0.2 -> 8.5-10 fps once the bridge conformed; facts, BSD-2-Clause-Patent). Ours conforms by getMetaClass (above); this
	 * says, once, what IOServiceMatching("AppleARMBacklight") and a class cast see, so a run names whether the conformance holds when
	 * the service is up (the other half, "launchctl print system/com.apple.libEDR" active, is the cedr case's). No registry change.
	 */
	{
		int edr = 1;
		(void)PE_parse_boot_argn("icebl_edr", &edr, sizeof(edr));
		if (edr != 0) {
			OSDictionary *match = IOService::serviceMatching("AppleARMBacklight");
			IOService *seen = match != NULL ? IOService::copyMatchingService(match) : NULL;
			const bool cast = bl->metaCast("AppleARMBacklight") != NULL;

			IOLog("icebl: edr: conformance: class cast to AppleARMBacklight %s; IOServiceMatching(AppleARMBacklight) finds %s "
			    "(icebl_edr=1; libEDR is claimed by EDRServer only if this holds)\n", cast ? "YES" : "NO",
			    seen == NULL ? "nothing yet" : (seen == (IOService *)bl ? "our service" : "another service"));
			OSSafeReleaseNULL(seen);
			OSSafeReleaseNULL(match);
		}
	}
	if (blm_native_on()) {
		IOLog("icebl: native: on (icebl_native=1): force-brightness-control <01>, corebrightnessd told hv_vmm_present 0 (%u reads "
		    "so far), the sandbox grant for WindowServer / corebrightnessd on this service\n",
		    __atomic_load_n(&blm_vmm_told, __ATOMIC_RELAXED));
	}
	/* what came of it, for the log: the requests so far, at 30 s, 2 min and then every 5 */
	for (unsigned tick = 0;; tick++) {
		IOSleep(tick == 0 ? 30000 : tick == 1 ? 90000 : 300000);
		IOLog("icebl: ui: %u requests so far, %u set a level; level now %u\n", __atomic_load_n(&blm_requests, __ATOMIC_RELAXED),
		    __atomic_load_n(&blm_sets, __ATOMIC_RELAXED), hakios_iceland_backlight_level());
	}
}

void
HakiosIcelandBacklightUIStart(IOService *provider)
{
	int on = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("icebl_ui", &on, sizeof(on)) || on != 1) {
		return;
	}
	if (kernel_thread_start(blm_run, provider, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
#endif /* !defined(XNU_TARGET_OS_OSX) */
