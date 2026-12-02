// SPDX-License-Identifier: BSD-2-Clause-Patent
/*
 * Start the source-built storage stack after the original storage family loads.
 *
 * Port of UniXNU-sheng's package/SourceStorage.cpp (UniXNU-sheng c5ffb46, BSD-2-Clause-Patent),
 * which is how UniXNU starts its macOS storage route: the Apple IOStorageFamily source is compiled
 * outside the kernel as UniXNUBlockStorageDevice, the transport (ours: VirtioMmioBlock, UniXNU
 * 4e1013e) subclasses it, and both metaclasses register late, between OSMetaClass::preModLoad()
 * and postModLoad(), so the collection's IOStorageFamily is the parent the linker never saw.
 *
 * What differs from sheng, and why:
 *
 *   - the transport is VirtioMmioBlock on the D11 top-level virtio-mmio nodes, not ShengUfs: the
 *     same archive serves QEMU now (S5) and the tablet later (S8) exactly as sheng's does.
 *   - a class-size mismatch between the collection's IOBlockStorageDevice and ours is logged and
 *     the start returns: sheng panics. A probe level that only finds an ABI difference should
 *     leave a record, not take the boot down with it (the difference is reported instead).
 *   - a transport that cannot start (a refused read included) is logged with the driver's counters
 *     and the boot goes on: sheng panics. The q24 negative control is a tampered image, and its
 *     expected evidence is the refusal, not a panic; the positive boot reaches the same root-media
 *     wait either way, so the two logs differ in the one line that matters.
 *   - iceland's root windows (S8-1, RootWindows.cpp) come over VirtIO (a disk no policy covers whole) or, with
 *     native-ufs-root=1, over UFS (NativeIcelandUfs.cpp, on the platform root as sheng's NativeUfs is): read only.
 *     icess_ufswait=<ms> sets how long that transport's whole-disk IOMedia is waited for (default 4000 sheng's
 *     page uses; 0 does not wait: the tablet publishes it at ~24.5 s, with the Data disk's, after this page
 *     returns, so the wait only ever timed out there, 91 of 91 runs).
 *   - the UFS Data store is NativeIcelandUfs.cpp's (S8-5), the boot log the UFS path's own (xnu
 *     hakios_iceland_ufs.c), no bench: the rest of sheng's page is S9's. The
 *     root policies are authenticated by the archive's own native_source_root_policies_load(),
 *     which the q23b probe (offline-owner-root-check=1) may already have run; a second call
 *     returns the same result without touching the bytes again.
 *
 * Nothing here changes root or AMFI policy. The device is read-only, it publishes an
 * IOBlockStorageDevice, and every 4 KiB block it hands to IOStorageFamily has been checked against
 * the authenticated policy of q23b (NativeVirtioBlock::readSectors -> vr_verify_block).
 */
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOPlatformExpert.h>
#include <IOKit/IORegistryEntry.h>
#include <IOKit/IOService.h>
#include <IOKit/storage/IOBlockStorageDevice.h>
#include <IOKit/IOBSD.h>
#include <libkern/OSKextLib.h>
#include <libkern/c++/OSBoolean.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSIterator.h>
#include <libkern/c++/OSNumber.h>
#include <libkern/c++/OSString.h>
#include <libkern/libkern.h>
#include <kern/thread.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>

extern kmod_info_t g_kernel_kmod_info;

// The metaclass constructors the archive carries: their __DATA,__mod_init_func entries are removed
// by build-source-storage.sh's llvm-objcopy step, and the symbols globalised, so that this page runs
// them between preModLoad() and postModLoad() instead of at Mach-O load time.
extern "C" void source_storage_base_init(void) __asm__("__GLOBAL__sub_I_UniXNUBlockStorageDevice.cpp");
extern "C" void source_storage_virtio_init(void) __asm__("__GLOBAL__sub_I_NativeVirtioBlock.cpp");
// iceland's root windows (S8-1) and their UFS transport, registered late like the others.
extern "C" void source_storage_root_windows_init(void) __asm__("__GLOBAL__sub_I_RootWindows.cpp");
extern "C" void source_storage_iceland_ufs_init(void) __asm__("__GLOBAL__sub_I_NativeIcelandUfs.cpp");
extern "C" volatile uint32_t native_root_windows;
extern "C" volatile uint32_t native_root_window_integrity_failures;
extern "C" volatile uint32_t native_root_window_read_failures;
extern "C" volatile uint64_t native_root_window_verified_blocks;
extern "C" volatile uint64_t native_root_window_requests;
extern "C" volatile uint64_t native_iceland_ufs_read_bytes;

// base/storage/verified_root_policies.cpp: the authenticated owner policies of q23b.
extern "C" bool native_source_root_policies_load(void);

// NativeVirtioBlock.cpp (4e1013e) counters, read-only here.
extern "C" volatile uint32_t native_virtio_ready;
extern "C" volatile uint32_t native_virtio_verified_devices;
extern "C" volatile uint32_t native_virtio_ambiguous_policies;
extern "C" volatile uint32_t native_virtio_integrity_failures;
extern "C" volatile uint32_t native_virtio_read_failures;
extern "C" volatile uint32_t native_virtio_read_requests;
extern "C" volatile uint64_t native_virtio_verified_blocks;
extern "C" volatile uint64_t native_virtio_sectors;

// NativeRamBlock.cpp (UniXNU RamBlock 4be2d7e): the Data seed disk. Its metaclass registers late
// like the others, so the page calls its constructor by name, and it reports through these globals.
extern "C" void source_storage_ram_init(void) __asm__("__GLOBAL__sub_I_NativeRamBlock.cpp");
extern "C" volatile uint32_t native_ram_block_ready;
extern "C" volatile uint64_t native_ram_block_bytes;
extern "C" volatile uint64_t native_ram_block_reads;
extern "C" volatile uint64_t native_ram_block_writes;
extern "C" volatile uint64_t native_ram_block_failures;
extern "C" volatile uint64_t native_ram_block_resident_bytes;
extern "C" volatile uint32_t native_ram_block_sparse;

// NativeRamBlock (4be2d7e) imports the board's persistent Data store weakly: native_ufs_store_*
// are UFS's (sheng's ShengUfs). Until S8-5 this page defined them to answer "no store" (strong
// definitions: the kernel is a fileset, and a weak reference still becomes a chained-fixup import,
// which the prelink refuses). Since S8-5 NativeIcelandUfs.cpp defines them over the kernel's data
// window; without data-persist, or without the UFS root, they still answer "no store" (mode 0) and the
// disk runs from the seed in RAM.

// NativeVirtioBlock's weak reference for a UFS window check. sheng links NativeUfs into the same
// archive; S8 brings ShengUfs here, and until then the answer is -1: the provider is not a UFS
// window, so the media player continues up the provider chain (NativeVirtioBlock.cpp:287).
extern "C" int
native_ufs_block_authenticates(IOService *, const char *, uint8_t *)
{
	return -1;
}

static const OSMetaClass *storageParent;
static bool attempted;

// Used only by the deferred source IOBlockStorageDevice metaclass constructor. The C++ class name
// stays IOBlockStorageDevice (only the metaclass is named UniXNUBlockStorageDevice), so the
// compiler-authored arm64e discriminators are unchanged, as sheng requires.
extern "C" const OSMetaClass *
native_source_storage_parent(void)
{
	if (!storageParent) {
		panic("SourceStorage: metaclass initialized before the original family");
	}
	return storageParent;
}

// The D11 nubs: a top-level ADT node with compatible exactly "virtio,mmio" (12 bytes, NUL included)
// and one reg window. IODTPlatformExpert::processTopLevel() published it as an IOPlatformDevice.
static bool
isVirtioMmioNub(IOService *nub)
{
	OSData *compatible = OSDynamicCast(OSData, nub->getProperty("compatible"));

	return compatible && compatible->getLength() == 12 &&
	       memcmp(compatible->getBytesNoCopy(), "virtio,mmio", 12) == 0;
}

// The first IOMedia whose provider chain reaches this block device: what IOStorageFamily published
// for it. Called after start(), whose registerService() runs IOService matching synchronously.
static IOService *
firstMediaOf(IOService *driver)
{
	OSDictionary *matching = IOService::serviceMatching("IOMedia");
	OSIterator *iterator = matching ? IOService::getMatchingServices(matching) : nullptr;
	if (matching) {
		matching->release();
	}
	if (!iterator) {
		return nullptr;
	}
	IOService *found = nullptr;
	while (OSObject *object = iterator->getNextObject()) {
		IOService *media = OSDynamicCast(IOService, object);
		if (!media) {
			continue;
		}
		IOService *provider = media;
		for (unsigned depth = 0; provider && depth < 8; ++depth) {
			if (provider == driver) {
				found = media;
				break;
			}
			provider = provider->getProvider();
		}
		if (found) {
			break;
		}
	}
	iterator->release();
	return found;
}

static void
logMedia(IOService *media)
{
	if (!media) {
		kprintf("SourceStorage: no IOMedia published\n");
		return;
	}
	OSString *name = OSDynamicCast(OSString, media->getProperty(kIOBSDNameKey));
	OSNumber *size = OSDynamicCast(OSNumber, media->getProperty(kIOMediaSizeKey));
	OSBoolean *whole = OSDynamicCast(OSBoolean, media->getProperty(kIOMediaWholeKey));
	OSString *content = OSDynamicCast(OSString, media->getProperty(kIOMediaContentKey));
	kprintf("SourceStorage: IOMedia %s%s%llu B, whole %d, content %s\n",
	    name ? "/dev/" : "", name ? name->getCStringNoCopy() : "(no BSD name)",
	    size ? (unsigned long long)size->unsigned64BitValue() : 0ULL,
	    whole && whole->isTrue(), content ? content->getCStringNoCopy() : "(none)");
}

// Any registry entry, by the properties every IOMedia carries. Nothing here casts to a class that
// lives in a kext (IOMedia::getMetaClass() is not a kernel symbol): the class name comes from the
// entry's own metaclass.
static void
logEntry(IORegistryEntry *entry, const char *tag)
{
	OSString *name = OSDynamicCast(OSString, entry->getProperty(kIOBSDNameKey));
	OSNumber *size = OSDynamicCast(OSNumber, entry->getProperty(kIOMediaSizeKey));
	OSNumber *blockSize = OSDynamicCast(OSNumber, entry->getProperty("Preferred Block Size"));
	OSBoolean *whole = OSDynamicCast(OSBoolean, entry->getProperty(kIOMediaWholeKey));
	OSString *content = OSDynamicCast(OSString, entry->getProperty(kIOMediaContentKey));
	const char *className = entry->getMetaClass() ? entry->getMetaClass()->getClassName() : "?";
	/* APFS publishes a volume's UUID as "UUID" (an OSString); the Data volume's is the seed's. */
	OSString *uuid = OSDynamicCast(OSString, entry->getProperty("UUID"));
	OSData *uuidData = OSDynamicCast(OSData, entry->getProperty("UUID"));
	char uuidText[40] = "";
	if (uuid) {
		kprintf("SourceStorage: %s %s %s%s %llu B, block %llu, whole %d, content %s, UUID %s\n", tag,
		    className, name ? "/dev/" : "", name ? name->getCStringNoCopy() : "(no BSD name)",
		    size ? (unsigned long long)size->unsigned64BitValue() : 0ULL,
		    blockSize ? (unsigned long long)blockSize->unsigned64BitValue() : 0ULL,
		    whole && whole->isTrue(), content ? content->getCStringNoCopy() : "(none)",
		    uuid->getCStringNoCopy());
		return;
	}
	if (uuidData && uuidData->getLength() == 16) {
		const uint8_t *b = (const uint8_t *)uuidData->getBytesNoCopy();
		snprintf(uuidText, sizeof(uuidText), "%02X%02X%02X%02X-%02X%02X-%02X%02X-%02X%02X-%02X%02X%02X%02X%02X%02X",
		    b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
	}
	kprintf("SourceStorage: %s %s %s%s %llu B, block %llu, whole %d, content %s%s%s\n", tag, className,
	    name ? "/dev/" : "", name ? name->getCStringNoCopy() : "(no BSD name)",
	    size ? (unsigned long long)size->unsigned64BitValue() : 0ULL,
	    blockSize ? (unsigned long long)blockSize->unsigned64BitValue() : 0ULL,
	    whole && whole->isTrue(), content ? content->getCStringNoCopy() : "(none)",
	    uuidText[0] ? ", UUID " : "", uuidText);
}

// The whole registry, looked at by properties rather than by class: every entry that carries a
// "Preferred Block Size" is media-like, and that includes whatever IOStorageFamily or APFS publish
// under names this archive cannot link against.
static unsigned
countMediaEntries(unsigned max, const char *tag)
{
	IORegistryIterator *iterator = IORegistryIterator::iterateOver(IORegistryEntry::getRegistryRoot(),
	    gIOServicePlane, kIORegistryIterateRecursively);
	if (!iterator) {
		kprintf("SourceStorage: no registry iterator\n");
		return 0;
	}
	unsigned count = 0;
	while (IORegistryEntry *entry = iterator->getNextObject()) {
		if (!entry->getProperty("Preferred Block Size")) {
			continue;
		}
		if (tag && count < max) {
			logEntry(entry, tag);
		}
		++count;
	}
	iterator->release();
	return count;
}

static void
reportChildren(IOService *driver, const char *tag)
{
	OSIterator *children = driver->getChildIterator(gIOServicePlane);
	if (!children) {
		kprintf("SourceStorage: %s: no children\n", tag);
		return;
	}
	unsigned count = 0;
	while (OSObject *object = children->getNextObject()) {
		IORegistryEntry *child = OSDynamicCast(IORegistryEntry, object);
		if (!child) {
			continue;
		}
		kprintf("SourceStorage: %s child %s (class %s)\n", tag, child->getName(),
		    child->getMetaClass() ? child->getMetaClass()->getClassName() : "?");
		++count;
	}
	children->release();
	kprintf("SourceStorage: %s: %u children\n", tag, count);
}

// The whole-disk IOMedia is published by IOStorageFamily's IOBlockStorageDriver, which matches the
// block device we registered. registerService() hands that match to a job thread
// (IOService::startMatching: sync is false unless the provider is synchronous), so the media is not
// there when start() returns: wait for it, and then for whatever the file systems publish on it.
static IOService *
waitForMediaOf(IOService *driver, unsigned milliseconds)
{
	for (unsigned waited = 0; waited < milliseconds; waited += 50) {
		IOService *media = firstMediaOf(driver);
		if (media) {
			return media;
		}
		IOSleep(50);
	}
	return nullptr;
}

static void
reportMedia(unsigned milliseconds)
{
	unsigned previous = countMediaEntries(4, "start");
	kprintf("SourceStorage: start: %u media-like registry entries\n", previous);
	for (unsigned waited = 0; waited <= milliseconds; waited += 100) {
		unsigned count = countMediaEntries(0, nullptr);
		if (count != previous) {
			previous = count;
			countMediaEntries(4, "new");
			kprintf("SourceStorage: new: %u media-like registry entries\n", count);
		}
		// A container and one volume is what APFS publishes for the OS image; stop there.
		if (count >= 3) {
			break;
		}
		IOSleep(100);
	}
}

// One transport per virtio nub. The counters are the driver's: verified_devices counts the devices
// that passed configureVerification(), integrity_failures every 4 KiB block the policy refused.
static unsigned
startTransports(IOService *provider, IOService **started, unsigned max)
{
	OSDictionary *matching = IOService::serviceMatching("IOPlatformDevice");
	OSIterator *iterator = matching ? IOService::getMatchingServices(matching) : nullptr;
	if (matching) {
		matching->release();
	}
	if (!iterator) {
		kprintf("SourceStorage: no platform nubs to search\n");
		return 0;
	}
	unsigned count = 0;
	while (OSObject *object = iterator->getNextObject()) {
		IOService *nub = OSDynamicCast(IOService, object);
		if (!nub || !isVirtioMmioNub(nub)) {
			continue;
		}
		IOService *driver = OSDynamicCast(IOService, OSMetaClass::allocClassWithName("NativeVirtioBlock"));
		if (!driver) {
			kprintf("SourceStorage: %s: no NativeVirtioBlock class\n", nub->getName());
			continue;
		}
		if (!driver->init()) {
			kprintf("SourceStorage: %s: init failed\n", nub->getName());
			continue;
		}
		if (!driver->attach(nub)) {
			kprintf("SourceStorage: %s: attach failed\n", nub->getName());
			continue;
		}
		if (!driver->start(nub)) {
			// The driver quiesces its DMA before it returns here; a refused read is
			// kIOReturnNotPrivileged inside readSectors, and the block it refused was never
			// copied out. Nothing was published.
			kprintf("SourceStorage: %s start failed: verified_devices=%u integrity_failures=%u "
			    "read_failures=%u ambiguous_policies=%u\n", nub->getName(),
			    native_virtio_verified_devices, native_virtio_integrity_failures,
			    native_virtio_read_failures, native_virtio_ambiguous_policies);
			continue;
		}
		kprintf("SourceStorage: driver-ready %s sectors=%llu verified_devices=%u "
		    "integrity_failures=%u verified_blocks=%llu ambiguous_policies=%u\n",
		    nub->getName(), (unsigned long long)native_virtio_sectors,
		    native_virtio_verified_devices, native_virtio_integrity_failures,
		    (unsigned long long)native_virtio_verified_blocks,
		    native_virtio_ambiguous_policies);
		if (count < max) {
			started[count] = driver;
		}
		++count;
	}
	iterator->release();
	(void)provider;
	return count;
}

// The Data seed the loader placed in /chosen/memory-map: UniXNU-sheng's start_data_disk()
// (package/SourceStorage.cpp:245-261), with this page's rule that a refused transport is logged and
// the boot goes on instead of a panic. The disk is NativeRamBlock (q33c); it imports a PackedRAMDisk
// extent table page by page and publishes an IOMedia, which APFS matches.
//
// The waiting is in a thread of its own: the media appears when IOStorageFamily's matching job runs
// and the volumes when APFS probes the media, both after this page has returned. Blocking here cost
// q33c 20 s of boot time (the 4 s media wait and an 8 s reporting loop); a kernel thread pays it while
// the boot continues.
static void
dataDiskReporter(void *parameter, wait_result_t)
{
	// The caller hands over a retained reference; this thread drops it when it is done.
	IOService *disk = static_cast<IOService *>(parameter);
	if (disk) {
		IOService *media = waitForMediaOf(disk, 4000);
		if (media) {
			logMedia(media);
		} else {
			kprintf("SourceStorage: no IOMedia for the Data disk after 4 s\n");
		}
	}
	unsigned reported = countMediaEntries(0, nullptr);
	kprintf("SourceStorage: with-data: %u media-like registry entries\n", reported);
	for (unsigned waited = 0; waited <= 12000; waited += 200) {
		unsigned count = countMediaEntries(0, nullptr);
		if (count != reported) {
			reported = count;
			countMediaEntries(8, "with-data");
			kprintf("SourceStorage: with-data: %u media-like registry entries\n", count);
		}
		IOSleep(200);
	}
	if (disk) {
		disk->release();
	}
}

static void
startDataDisk(IOService *provider)
{
	IORegistryEntry *map = IORegistryEntry::fromPath("/chosen/memory-map", gIODTPlane);
	const bool seed = map && (map->getProperty("PackedRAMDisk") != nullptr ||
	    map->getProperty("RAMDisk") != nullptr);
	if (map) {
		map->release();
	}
	if (!seed) {
		kprintf("SourceStorage: no Data seed in /chosen/memory-map\n");
		return;
	}
	IOService *disk = OSDynamicCast(IOService, OSMetaClass::allocClassWithName("NativeRamBlock"));
	if (!disk) {
		kprintf("SourceStorage: no NativeRamBlock class\n");
		return;
	}
	const char *step = !disk->init() ? "init" : !disk->attach(provider) ? "attach" :
	    !disk->start(provider) ? "start" : nullptr;
	if (step) {
		kprintf("SourceStorage: Data disk %s failed\n", step);
		disk->release();
		return;
	}
	kprintf("SourceStorage: Data disk started: ready=%u bytes=%llu sparse=%u resident=%llu\n",
	    native_ram_block_ready, (unsigned long long)native_ram_block_bytes,
	    native_ram_block_sparse, (unsigned long long)native_ram_block_resident_bytes);
	thread_t reporter;
	disk->retain();
	if (kernel_thread_start(dataDiskReporter, disk, &reporter) == KERN_SUCCESS) {
		thread_deallocate(reporter);
	} else {
		kprintf("SourceStorage: no thread for the Data disk report\n");
		disk->release();
	}
}

extern "C" void
native_source_storage_start(void)
{
	unsigned enabled = 0;
	if (!PE_parse_boot_argn("native-source-storage", &enabled, sizeof(enabled)) || enabled != 1 ||
	    attempted) {
		return;
	}
	attempted = true;

	OSReturn status = OSKextLoadKextWithIdentifier("com.apple.iokit.IOStorageFamily");
	if (status != kOSReturnSuccess) {
		panic("SourceStorage: IOStorageFamily load failed %x", status);
	}
	const OSSymbol *name = OSSymbol::withCString("IOBlockStorageDevice");
	storageParent = name ? OSMetaClass::getMetaClassWithName(name) : nullptr;
	if (name) {
		name->release();
	}
	if (!storageParent) {
		kprintf("SourceStorage: the collection has no IOBlockStorageDevice\n");
		return;
	}
	// The ABI gate: our source class must be the collection's class, field for field. The macOS
	// IOStorageFamily members (doLockUnlockMedia, reportLockability, reportPollRequirements and
	// IOStorage.h's fields) are compiled in by the TARGET_OS_OSX define; without them every later
	// vtable slot sits three slots early.
	if (storageParent->getClassSize() != sizeof(IOBlockStorageDevice)) {
		kprintf("SourceStorage: original base layout %u differs from source %lu: not starting\n",
		    storageParent->getClassSize(), (unsigned long)sizeof(IOBlockStorageDevice));
		return;
	}

	// Authenticate the policies before registering hardware-facing classes. The firmware hands
	// over the envelope; the trusted anchor is compiled in (base/storage/verified_root_policies.cpp).
	if (!native_source_root_policies_load()) {
		panic("SourceStorage: root policy handoff or authentication failed");
	}
	status = OSKextLoadKextWithIdentifier("com.apple.filesystems.apfs");
	if (status != kOSReturnSuccess) {
		panic("SourceStorage: APFS load failed %x", status);
	}
	void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
	if (!handle) {
		panic("SourceStorage: cannot begin class registration");
	}
	source_storage_base_init();
	source_storage_virtio_init();
	source_storage_root_windows_init();
	source_storage_iceland_ufs_init();
	source_storage_ram_init();
	status = OSMetaClass::postModLoad(handle);
	if (status != kOSReturnSuccess) {
		panic("SourceStorage: class registration failed %x", status);
	}

	OSDictionary *matching = IOService::serviceMatching("IOPlatformExpertDevice");
	IOService *provider = matching ? IOService::waitForMatchingService(matching, 5000000000ULL) : nullptr;
	if (matching) {
		matching->release();
	}
	if (!provider) {
		panic("SourceStorage: platform root unavailable");
	}
	IOService *started[4] = {};
	unsigned count = startTransports(provider, started, 4);
	kprintf("SourceStorage: %u verified block device%s started (verified_devices=%u)\n", count,
	    count == 1 ? "" : "s", native_virtio_verified_devices);
	// iceland's UFS (S8-1): the root windows of userdata on LUN 0, through the kernel's read-only UFS path.
	unsigned ufsRoot = 0;
	// icess_ufswait=<ms>: how long the UFS root windows' whole-disk IOMedia is waited for, default 4000 as
	// before. On the tablet it is never published inside that window (91 of 91 runs, "no IOMedia for
	// NativeIcelandUfs after 4 s"): the media is registered at ~24.5 s, with the Data disk's, after this
	// page has returned, so 0 skips the wait and the 4 s of boot time it cost.
	unsigned ufsWait = 4000;
	PE_parse_boot_argn("icess_ufswait", &ufsWait, sizeof(ufsWait));
	IOService *ufsStarted = nullptr;
	if (PE_parse_boot_argn("native-ufs-root", &ufsRoot, sizeof(ufsRoot)) && ufsRoot == 1) {
		IOService *ufs = OSDynamicCast(IOService, OSMetaClass::allocClassWithName("NativeIcelandUfs"));
		const char *step = !ufs ? "class" : !ufs->init() ? "init" : !ufs->attach(provider) ? "attach" : nullptr;
		if (!step && !ufs->start(provider)) {
			ufs->detach(provider);
			step = "start";
		}
		if (step) {
			kprintf("SourceStorage: UFS root %s failed: root_windows=%u read_failures=%u\n", step,
			    native_root_windows, native_root_window_read_failures);
			OSSafeReleaseNULL(ufs);
		} else {
			kprintf("SourceStorage: driver-ready NativeIcelandUfs root_windows=%u ufs_read_bytes=%llu\n",
			    native_root_windows, (unsigned long long)native_iceland_ufs_read_bytes);
			if (count < 4) {
				started[count] = ufs;
				ufsStarted = ufs;
			}
			++count;
			ufs->release();         // (the registry keeps it)
		}
	}
	for (unsigned index = 0; index < count && index < 4; ++index) {
		reportChildren(started[index], "after-start");
		const bool ufsTransport = ufsStarted && started[index] == ufsStarted;
		if (ufsTransport && ufsWait == 0) {
			kprintf("SourceStorage: icess_ufswait=0: not waiting for the UFS root windows' IOMedia (reported after the Data disk)\n");
			continue;
		}
		const unsigned milliseconds = ufsTransport ? ufsWait : 4000;
		IOService *media = waitForMediaOf(started[index], milliseconds);
		if (media) {
			logMedia(media);
		} else if (milliseconds == 4000) {
			kprintf("SourceStorage: no IOMedia for %s after 4 s\n", started[index]->getName());
		} else {
			kprintf("SourceStorage: no IOMedia for %s after %u ms\n", started[index]->getName(), milliseconds);
		}
	}
	// q33c: the packed Data seed, after the verified transports (sheng starts UFS, then the Data disk).
	startDataDisk(provider);
	if (count) {
		// The container and its volumes are published by APFS matching that media, again on the
		// matching job thread; report them when they stop growing (or after 8 s).
		reportMedia(8000);
		kprintf("SourceStorage: done: verified_devices=%u integrity_failures=%u verified_blocks=%llu "
		    "read_requests=%u read_failures=%u\n", native_virtio_verified_devices,
		    native_virtio_integrity_failures, (unsigned long long)native_virtio_verified_blocks,
		    native_virtio_read_requests, native_virtio_read_failures);
		kprintf("SourceStorage: root windows: %u published, requests=%llu verified_blocks=%llu "
		    "integrity_failures=%u read_failures=%u ufs_read_bytes=%llu\n", native_root_windows,
		    (unsigned long long)native_root_window_requests, (unsigned long long)native_root_window_verified_blocks,
		    native_root_window_integrity_failures, native_root_window_read_failures,
		    (unsigned long long)native_iceland_ufs_read_bytes);
	}
}
