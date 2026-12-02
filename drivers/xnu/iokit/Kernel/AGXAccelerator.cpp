/*
 * AGXAccelerator: macOS 27's Metal accelerator for the Pad's Adreno 840 (S11 g6a; plan D21: our A840 hardware half under
 * UniXNU's OS contract). macOS only (XNU_TARGET_OS_OSX); the iPadOS path keeps RedwoodGPU's IOAcceleratorES naming.
 *
 * What macOS asks for (read in UniXNU and in lenzhang's piano, read only; no code of theirs is copied):
 *   - Metal makes a device only for a registry IOAccelerator: IOGPU's +[IOGPUMetalDevice registerAcceleratorService:] loads
 *     <MetalPluginName>.bundle from /Library/GPUBundles; with none, WindowServer waits 30 s and aborts (piano 11-10
 *     package/NativeSoftGpu/NativeSoftGpu.cpp:5-10; piano 613a209 docs/drivers/soft-metal.md:19).
 *   - The C++ class is named AGXAccelerator and derives from IOGraphicsFamily's IOAccelerator, a 136-byte class with no
 *     operational overrides (UniXNU 9248bdac scripts/data/ioaccelerator-base-abi-26C5035r.json:2-21, read from this
 *     kernelcache, d1003b51...; AdrenoMetal c1351337 OriginalAcceleratorABI.h:8-14). Turnip matches that name
 *     (TU_DARWIN_SERVICE=AGXAccelerator) and macOS's sandbox profiles admit it (Adreno740 a8fa18f
 *     NativeAdrenoAccelerator.cpp:7-8; piano 613a209 docs/drivers/gpu-userspace.md:158-159).
 *   - Its personality carries MetalPluginName NativeAdrenoMetal and MetalPluginClassName NativeAdrenoMetalDevice in match
 *     category IOAccelerator, and matches the nub the GPU stack publishes once the GPU is up, NativeAdrenoGpuPublished:
 *     before that WindowServer must find no accelerator (piano 613a209 docs/drivers/gpu.md:43-45, gpu-userspace.md:160-163).
 *   - The render server is WindowServer, where iPadOS has backboardd (Adreno740 7487f72 NativeAdrenoPublish.cpp:28-35).
 *
 * How the class gets IOAccelerator as its superclass without a link to IOGraphicsFamily: it is C++-derived from IOService
 * (the same 136 bytes; every virtual is IOService's, as IOAccelerator overrides none: the JSON above,
 * "operational_overrides": []), and its OSMetaClass is made at run time, once IOGraphicsFamily is loaded, with
 * IOAccelerator's metaclass (found by name) as its superclass, between OSMetaClass::preModLoad and postModLoad for the
 * kernel. UniXNU registers its late classes the same way (Adreno740 a8fa18f NativeAdrenoAccelerator.cpp:5-8, UniXNU
 * 9248bdac scripts/build-adreno740-accelerator.py:2-5), and binds the base's constructor, destructor and metaclass by
 * address (ibid. :92-94); this one finds the metaclass by name and needs neither of the others: they are IOService's.
 * IOKit's class matching, OSDynamicCast and IOObjectConformsTo all walk the metaclass chain, so to every one of them the
 * object is an IOAccelerator. The base is checked first (IOService's direct subclass, IOService's size), or nothing is
 * registered. The late registration needs libkern's lock order (OSKext.cpp, OSKextLockForModLoad).
 *
 * Boot-arg iceagx=1: publish the accelerator at boot without a GPU behind it (the QEMU / desk proof of the IOKit side): the
 * class, the nub, the matched personality, the registry entry that IOServiceMatching("IOAccelerator") finds. Every open is
 * named in the log, and refused unless iceagx_client=1 (below). Without it nothing here runs, unless the GPU's
 * persistent service names the plug-in (icegpu=6 icegpu_persist=1 icegpu_metal=1: RedwoodGPUNameMetalPlugin publishes, and
 * withdraws on the way down). Lines start with "agx: ".
 * Boot-arg iceagx_client=1: open type 0x4147 gets AGXDeviceUserClient, the NativeAdreno ABI v2 user client (g6b-1). While the
 * GPU serves (icegpu=6: the stage-6 API of hakios_iceland_gpu.c is up) a connection gets its own GPU space and every method:
 * buffers (BoAlloc, BoImport, BoMap, BoFree, CPU views), submissions and fences, queues, the device facts, metadata. With no
 * GPU it stays g6b-0's skeleton: the selector probe and Query answered, every other method refused (below).
 * Boot-arg iceagx_selftest=1 (with iceagx_client=1): a kernel client drives the skeleton's wire once after the publish.
 * iceagx_selftest=2: a kernel client drives every method (on the A840 when the GPU is up: the tablet probe's window,
 * agx_probe_window; else the skeleton's refusals); =3 the same on a software stand-in of the GPU (QEMU). One PASS/FAIL line.
 * Diagnostic boot-args (g6b-2; the defaults are the client's own way, the other values only to tell a part in a run):
 * iceagx_wc=0 gives owned buffers g6b-1's kind (agx_wc_explicit); iceagx_full=0 gives the client's submissions the kit's
 * plain form instead of Turnip's (hakios_iceland_gpu.c agx_full_form). iceagx_cc=0 keeps Query's flag 2 (owned-coherent)
 * off (agx_owned_coherent).
 */
#include <IOKit/IOLib.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <IOKit/IOCatalogue.h>
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOPlatformExpert.h>
#include <libkern/OSKextLib.h>
#include <libkern/OSAtomic.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSArray.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSString.h>
#include <libkern/c++/OSSymbol.h>
#include <os/cpp_util.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <mach/mach_time.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <vm/memory_types.h>

#if defined(XNU_TARGET_OS_OSX)

extern "C" void proc_selfname(char * buf, int size);
extern "C" int proc_selfpid(void);
/* (osfmk/vm/pmap.h:401-409; the SPTM pmap's: pmap.c:10320, :11165) */
extern "C" unsigned int pmap_cache_attributes(ppnum_t pn);
extern "C" void pmap_set_cache_attributes(ppnum_t pn, unsigned int cacheattr);

/* the contract's names (piano 613a209 docs/drivers/gpu-userspace.md:158-165, gpu.md:43-45) */
static const char kAGXClassName[] = "AGXAccelerator";
static const char kAGXBaseName[] = "IOAccelerator";
static const char kAGXBaseKext[] = "com.apple.iokit.IOGraphicsFamily";
static const char kAGXNubName[] = "NativeAdrenoGpuPublished";
static const char kAGXPluginName[] = "NativeAdrenoMetal";
static const char kAGXPluginClassName[] = "NativeAdrenoMetalDevice";
static const char kAGXMatchCategory[] = "IOAccelerator";
/* Adreno740 7487f72 NativeAdrenoPublish.cpp:28-35: the process that composes the display */
static const char kRenderServer[] = "WindowServer";

extern "C" {
const char * agx_render_server(void);
bool agx_is_render_server(const char * name, size_t size);
bool agx_accelerator_publish(const char * why);
void agx_accelerator_withdraw(const char * why);
void agx_accelerator_boot(void);
void agx_probe_window(void);
}

static bool agx_selftest_done;          /* (the publish ran the self-test the boot-args ask for) */

const char *
agx_render_server(void)
{
	return kRenderServer;
}

/* (the g6b user client gives the render server slot 0 and its window, as Adreno740's AGXDeviceUserClient::mount does) */
bool
agx_is_render_server(const char * name, size_t size)
{
	return name != NULL && strncmp(name, kRenderServer, size) == 0;
}

/* ---- the nub the GPU stack publishes once the GPU is up ------------------------------------------------------------ */

class NativeAdrenoGpuPublished : public IOService
{
	OSDeclareDefaultStructors(NativeAdrenoGpuPublished);
};

OSDefineMetaClassAndStructors(NativeAdrenoGpuPublished, IOService);

/* ---- the accelerator: an IOService in C++, an IOAccelerator to IOKit (its metaclass is made late) ------------------ */

class AGXAccelerator : public IOService
{
public:
	class MetaClass : public OSMetaClass
	{
public:
		MetaClass(const OSMetaClass * base);
		virtual OSObject * alloc() const APPLE_KEXT_OVERRIDE;
	};
	static MetaClass * gMeta;

	AGXAccelerator(void);
	virtual const OSMetaClass * getMetaClass() const APPLE_KEXT_OVERRIDE;
	virtual bool start(IOService * provider) APPLE_KEXT_OVERRIDE;
	using IOService::newUserClient;
	virtual IOReturn newUserClient(task_t owningTask, void * securityID, UInt32 type, OSDictionary * properties,
	    IOUserClient ** handler) APPLE_KEXT_OVERRIDE;
	using IOService::copyProperty;
	virtual OSObject * copyProperty(const OSSymbol * key) const APPLE_KEXT_OVERRIDE;
	virtual OSObject * copyProperty(const OSString * key) const APPLE_KEXT_OVERRIDE;
	virtual OSObject * copyProperty(const char * key) const APPLE_KEXT_OVERRIDE;
protected:
	virtual ~AGXAccelerator() APPLE_KEXT_OVERRIDE;
	_OS_ADD_OPERATOR_PROTO
};

AGXAccelerator::MetaClass * AGXAccelerator::gMeta;
/* the metaclass's own storage: made once, by agx_class_register(), and never freed (a registered class stays) */
static uint8_t agx_meta_storage[sizeof(AGXAccelerator::MetaClass)]
__attribute__((aligned(alignof(AGXAccelerator::MetaClass))));

AGXAccelerator::MetaClass::MetaClass(const OSMetaClass * base) : OSMetaClass(kAGXClassName, base, sizeof(AGXAccelerator))
{
}

OSObject *
AGXAccelerator::MetaClass::alloc() const
{
	return new AGXAccelerator;
}

AGXAccelerator::AGXAccelerator(void) : IOService(gMeta)
{
	gMeta->instanceConstructed();   /* (OSObject::free calls instanceDestructed) */
}

AGXAccelerator::~AGXAccelerator()
{
}

const OSMetaClass *
AGXAccelerator::getMetaClass() const
{
	return gMeta;
}

OSDefineOperatorMethods(AGXAccelerator)

static volatile SInt32 agx_opens, agx_reads;

bool
AGXAccelerator::start(IOService * provider)
{
	OSString * plugin, * pluginClass;
	const OSMetaClass * base = gMeta->getSuperClass();
	const OSSymbol * kext = base != NULL ? base->getKmodName() : NULL;

	/* (the kernel's __TEXT has ~4 KB to spare in the collection's hole: these lines are kept short) */
	if (!IOService::start(provider)) {
		return false;
	}
	setProperty("NativeAdrenoRenderServer", kRenderServer);
	plugin = OSDynamicCast(OSString, getProperty("MetalPluginName"));
	pluginClass = OSDynamicCast(OSString, getProperty("MetalPluginClassName"));
	registerService();
	IOLog("agx: started on %s: plugin %s / %s, render server %s, super %s (%s, %u B)\n", provider->getName(),
	    plugin != NULL ? plugin->getCStringNoCopy() : "?", pluginClass != NULL ? pluginClass->getCStringNoCopy() : "?",
	    kRenderServer, base != NULL ? base->getClassName() : "?", kext != NULL ? kext->getCStringNoCopy() : "?",
	    base != NULL ? base->getClassSize() : 0);
	return true;
}

/* ---- g6b: the NativeAdreno ABI v2 user client ------------------------------------------------------------------------ */

/*
 * The wire of NativeAdreno ABI v2 as Turnip's darwin backend and the NativeAdrenoMetal plugin speak it (the CI-built ones:
 * UniXNU 9248bdac, Adreno740 a8fa18f NativeAdrenoABI.h:13-35 methods, :36-164 the records, :165-181 the sizes; open type
 * 0x4147 and the 'NTNL' tunnel: NativeAdrenoPublish.cpp:68, 1039-1095; piano 613a209 docs/drivers/gpu-userspace.md:164-192).
 * Facts of the wire, re-typed: the records and their sizes, exact both ways (NativeAdrenoUserClient.cpp:541-565).
 */
enum : uint32_t {
	kAGXOpenType = 0x4147,          /* NativeAdrenoPluginOpenType */
	kAGXTunnelMagic = 0x4e544e4c,   /* 'NTNL': {magic, method, payload} on any admitted selector */
	kAGXTunnelProbe = 0xffffffff,   /* the selector probe: answers success, nothing else */
	kAGXAbiVersion = 2,
	kAGXMethods = 18,               /* Query 1 .. Note 18 */
	kAGXMaxBuffers = 128,           /* NativeAdrenoAbiMaxBuffers */
	kAGXParamsHostImport = 1,       /* Query flag: BoImport pins the caller's pages */
	kAGXParamsOwnedCoherent = 2,    /* Query flag: owned BOs may be mapped "cached" by the CPU (agx_owned_coherent) */
	kAGXDeviceClientIova = 1,       /* GetDeviceInfo flag: the client chooses BO addresses */
	kAGXQueues = 32,                /* queue ids 0..31 (0 open from the start); all ride the one ring */
};
enum : uint32_t {
	mQuery = 1, mBoAlloc, mBoMap, mBoFree, mSubmit, mWaitFence, mGetTimestamp, mGetStatus, mSetMetadata, mGetMetadata,
	mCreateQueue, mCloseQueue, mBoCpuMap, mBoCpuUnmap, mGetDeviceInfo, mBoImport, mSetPriority, mNote
};
struct AGXAbiParams {           /* NativeAdrenoAbiParams */
	uint32_t abi_version, input_bits, output_bits, flags;
	uint64_t max_bo_bytes;
};
struct AGXAbiBoAlloc {
	uint64_t bytes;
	uint32_t align_log2, contiguous;
};
struct AGXAbiHandle {           /* BoAllocReply (also BoImport's), BoFree, BoCpuMap */
	uint64_t handle;
};
struct AGXAbiBoImport {
	uint64_t address, bytes;
};
struct AGXAbiBoMap {
	uint64_t handle, iova;
	uint32_t permissions, writeback, shareability, reserved;
};
struct AGXAbiU64 {              /* BoMapReply, SubmitReply, Timestamp, Queue / QueueReply */
	uint64_t value;
};
struct AGXAbiSubmitBuffer {
	uint64_t handle, iova, bytes;
};
struct AGXAbiSubmit {
	uint32_t buffer_count, reserved;
	uint64_t queue, wait_fence, wait_timeout_ns;
	AGXAbiSubmitBuffer buffers[kAGXMaxBuffers];
};
struct AGXAbiWaitFence {
	uint64_t fence, timeout_ns;
};
struct AGXAbiMetadata {
	uint64_t handle;
	uint32_t bytes, reserved;
	char text[64];
};
struct AGXAbiCpuMapReply {
	uint32_t token, reserved;
	uint64_t bytes;
};
struct AGXAbiCpuUnmap {
	uint64_t handle;
	uint32_t token, reserved;
};
struct AGXAbiPriority {
	uint32_t foreground, background;
};
struct AGXAbiNote {
	uint32_t kind, count, words[30];
};
struct AGXAbiDeviceInfo {
	uint32_t chip_id, gmem_bytes;
	uint64_t gmem_base, uche_trap_base, va_start, va_size;
	uint32_t highest_bank_bit, ubwc_swizzle, macrotile_mode, ubwc_version, flags, reserved;
};
static_assert(sizeof(AGXAbiParams) == 24 && sizeof(AGXAbiBoAlloc) == 16 && sizeof(AGXAbiBoMap) == 32, "ABI v2 records");
static_assert(sizeof(AGXAbiSubmit) == 32 + 24 * kAGXMaxBuffers && sizeof(AGXAbiMetadata) == 80, "ABI v2 records");
static_assert(sizeof(AGXAbiCpuMapReply) == 16 && sizeof(AGXAbiCpuUnmap) == 16 && sizeof(AGXAbiNote) == 128, "ABI v2 records");
static_assert(sizeof(AGXAbiDeviceInfo) == 64 && sizeof(AGXAbiWaitFence) == 16 && sizeof(AGXAbiBoImport) == 16, "ABI v2 records");
/* in / out bytes of methods 1..18 (Query, BoAlloc, BoMap, BoFree, Submit, WaitFence, GetTimestamp, GetStatus, SetMetadata,
 * GetMetadata, CreateQueue, CloseQueue, BoCpuMap, BoCpuUnmap, GetDeviceInfo, BoImport, SetPriority, Note) */
static const uint16_t agx_in[kAGXMethods + 1] = { 0, 0, 16, 32, 8, 32 + 24 * 128, 16, 0, 0, 80, 80, 8, 8, 8, 16, 0, 16, 8, 128 };
static const uint16_t agx_out[kAGXMethods + 1] = { 0, 24, 8, 8, 0, 8, 0, 8, 16, 0, 80, 8, 0, 16, 0, 64, 8, 0, 0 };

/*
 * The GPU half: the A840's, in hakios_iceland_gpu.c (spaces, maps, the ring, fences: the stage-6 API the tablet probe proved,
 * runs/g6-probe-2/20261114-110401), never duplicated here. A space per connection (its own tables and ASID), the window
 * [4 GB, 8 GB) in each; Turnip's submission form (RedwoodGPU's `full`). iceagx_selftest=3 swaps in a software stand-in for
 * the self-test's own connections (QEMU: no GPU), below.
 */
struct AGXGpu {
	const char * name;
	bool (*up)(void);
	int (*space_create)(uint32_t * space);
	void (*space_destroy)(uint32_t space);
	int (*map)(uint32_t space, uint64_t va, const uint64_t * pa, uint32_t pages, bool read_only);
	int (*unmap)(uint32_t space, uint64_t va, uint64_t size);
	int (*submit)(uint32_t space, const uint64_t * ib, const uint32_t * dwords, uint32_t n, uint32_t * fence);
	bool (*done)(uint32_t fence);
	int (*wait)(uint32_t fence, uint32_t ms);
	uint64_t (*ticks)(void);
	void (*facts)(uint32_t * chip, uint64_t * gmem_base, uint64_t * trap, uint64_t * va_start, uint64_t * va_size);
};

extern "C" {
bool hakios_iceland_gpu_agx_up(void);
int hakios_iceland_gpu_space_create(uint32_t * space);
void hakios_iceland_gpu_space_destroy(uint32_t space);
int hakios_iceland_gpu_agx_map(uint32_t id, uint64_t va, const uint64_t * pa, uint32_t pages, bool read_only);
int hakios_iceland_gpu_agx_map_cc(uint32_t id, uint64_t va, const uint64_t * pa, uint32_t pages, bool read_only, bool cached);
uint32_t hakios_iceland_gpu_agx_cc(void);
int hakios_iceland_gpu_unmap(uint32_t space, uint64_t gpuva, uint64_t size);
int hakios_iceland_gpu_agx_submit(uint32_t id, const uint64_t * ib, const uint32_t * dwords, uint32_t n, uint32_t * fence);
bool hakios_iceland_gpu_agx_done(uint32_t fence);
int hakios_iceland_gpu_wait(uint32_t fence, uint32_t ms);
uint64_t hakios_iceland_gpu_agx_ticks(void);
void hakios_iceland_gpu_agx_facts(uint32_t * chip, uint64_t * gmem_base, uint64_t * trap, uint64_t * va_start, uint64_t * va_size);
unsigned int ml_phys_read_word(vm_offset_t paddr);
void ml_phys_write_word(vm_offset_t paddr, unsigned int data);
void flush_dcache64(addr64_t addr, unsigned count, int phys);
bool hakios_iceland_gpu_tlbkeep(void);          /* PUD-G2: icegpu_tlbkeep=1 */
bool hakios_iceland_gpu_say_nth(uint32_t n);    /* PUD-G3: icegpu_subchk=1's line limit */
}

static const AGXGpu agx_a840 = {
	"A840", hakios_iceland_gpu_agx_up, hakios_iceland_gpu_space_create, hakios_iceland_gpu_space_destroy,
	hakios_iceland_gpu_agx_map, hakios_iceland_gpu_unmap, hakios_iceland_gpu_agx_submit, hakios_iceland_gpu_agx_done,
	hakios_iceland_gpu_wait, hakios_iceland_gpu_agx_ticks, hakios_iceland_gpu_agx_facts
};

/*
 * The software stand-in (iceagx_selftest=3 only, the self-test's kernel connections only, one thread): a space is a list of
 * 4 KB pages; a submission runs its IBs' CP_MEM_WRITE packets (PM4 type 7, opcode 0x3d: address, values) on the CPU through
 * the physical pages, each write pushed out of the cache; every fence is done when it is returned. Nothing reaches hardware.
 */
struct AGXSoftPage {
	uint64_t va, pa;
};
static struct {
	bool used;
	AGXSoftPage * pages;
	uint32_t n, cap;
} agx_soft[8];
static bool agx_soft_on;
static uint32_t agx_soft_fence = 16, agx_soft_writes;

static bool
agx_soft_up(void)
{
	return agx_soft_on;
}

static int
agx_soft_create(uint32_t * space)
{
	for (uint32_t i = 0; i < 8; i++) {
		if (!agx_soft[i].used) {
			agx_soft[i].used = true;
			agx_soft[i].n = 0;
			*space = i;
			return 0;
		}
	}
	return -1;
}

static void
agx_soft_destroy(uint32_t space)
{
	if (space < 8 && agx_soft[space].used) {
		if (agx_soft[space].pages != NULL) {
			IODeleteData(agx_soft[space].pages, AGXSoftPage, agx_soft[space].cap);
		}
		bzero(&agx_soft[space], sizeof(agx_soft[space]));
	}
}

static int
agx_soft_map(uint32_t space, uint64_t va, const uint64_t * pa, uint32_t pages, bool read_only)
{
	(void)read_only;
	if (space >= 8 || !agx_soft[space].used) {
		return -1;
	}
	for (uint32_t i = 0; i < pages; i++) {
		if (agx_soft[space].n == agx_soft[space].cap) {
			uint32_t cap = agx_soft[space].cap ? 2 * agx_soft[space].cap : 64;
			AGXSoftPage * made = IONewData(AGXSoftPage, cap);

			if (made == NULL) {
				return -1;
			}
			if (agx_soft[space].pages != NULL) {
				memcpy(made, agx_soft[space].pages, agx_soft[space].n * sizeof(AGXSoftPage));
				IODeleteData(agx_soft[space].pages, AGXSoftPage, agx_soft[space].cap);
			}
			agx_soft[space].pages = made;
			agx_soft[space].cap = cap;
		}
		agx_soft[space].pages[agx_soft[space].n++] = { va + 4096ull * i, pa[i] };
	}
	return 0;
}

static int
agx_soft_unmap(uint32_t space, uint64_t va, uint64_t size)
{
	if (space >= 8 || !agx_soft[space].used) {
		return -1;
	}
	for (uint32_t i = 0; i < agx_soft[space].n;) {
		if (agx_soft[space].pages[i].va >= va && agx_soft[space].pages[i].va < va + size) {
			agx_soft[space].pages[i] = agx_soft[space].pages[--agx_soft[space].n];
		} else {
			i++;
		}
	}
	return 0;
}

static uint64_t
agx_soft_pa(uint32_t space, uint64_t va)
{
	for (uint32_t i = 0; i < agx_soft[space].n; i++) {
		if (agx_soft[space].pages[i].va == (va & ~0xfffull)) {
			return agx_soft[space].pages[i].pa | (va & 0xffc);
		}
	}
	return 0;
}

static int
agx_soft_submit(uint32_t space, const uint64_t * ib, const uint32_t * dwords, uint32_t n, uint32_t * fence)
{
	if (space >= 8 || !agx_soft[space].used) {
		return -1;
	}
	for (uint32_t b = 0; b < n; b++) {
		uint32_t w[64];
		uint32_t count = dwords[b] < 64 ? dwords[b] : 64;

		for (uint32_t i = 0; i < count; i++) {
			uint64_t pa = agx_soft_pa(space, ib[b] + 4ull * i);

			if (pa == 0) {
				return -1;              /* (a fault: the IB is not in the space) */
			}
			flush_dcache64(pa, 4, TRUE);    /* (the CPU wrote it through a write-combined view) */
			w[i] = ml_phys_read_word((vm_offset_t)pa);
		}
		for (uint32_t i = 0; i < count;) {
			uint32_t h = w[i], words = (h >> 28) == 7 ? (h & 0x3fff) : (h >> 28) == 4 ? (h & 0x7f) : 0;

			if ((h >> 28) == 7 && ((h >> 16) & 0x7f) == 0x3d && words >= 3 && i + words < count) {
				uint64_t at = w[i + 1] | (uint64_t)w[i + 2] << 32;

				for (uint32_t k = 3; k <= words; k++) {
					uint64_t pa = agx_soft_pa(space, at + 4ull * (k - 3));

					if (pa == 0) {
						return -1;
					}
					ml_phys_write_word((vm_offset_t)pa, w[i + k]);
					flush_dcache64(pa, 4, TRUE);
					agx_soft_writes++;
				}
			}
			i += 1 + words;
		}
	}
	*fence = ++agx_soft_fence;
	return 0;
}

static bool
agx_soft_done(uint32_t fence)
{
	return (int32_t)(agx_soft_fence - fence) >= 0;
}

static int
agx_soft_wait(uint32_t fence, uint32_t ms)
{
	(void)ms;
	return agx_soft_done(fence) ? 0 : -1;
}

static uint64_t
agx_soft_ticks(void)
{
	return mach_absolute_time();
}

static void
agx_soft_facts(uint32_t * chip, uint64_t * gmem_base, uint64_t * trap, uint64_t * va_start, uint64_t * va_size)
{
	*chip = 0x44050a31;             /* (the A840's, as the stand-in answers; Fedora's msm chip id) */
	*gmem_base = 0x4000000;
	*trap = 0x1fffffffff000ull;
	*va_start = 0x100000000ull;
	*va_size = 0x100000000ull;
}

static const AGXGpu agx_softgpu = {
	"software stand-in", agx_soft_up, agx_soft_create, agx_soft_destroy, agx_soft_map, agx_soft_unmap, agx_soft_submit,
	agx_soft_done, agx_soft_wait, agx_soft_ticks, agx_soft_facts
};

/* the CPU's lines of [start, start + size) cleaned and invalidated (DC CIVAC works on the physical line whatever the view) */
static void
agx_push(const void * start, size_t size)
{
	for (uintptr_t a = (uintptr_t)start & ~(uintptr_t)63; a < (uintptr_t)start + size; a += 64) {
		__asm__ volatile ("dc civac, %0" : : "r" (a) : "memory");
	}
	__asm__ volatile ("dsb sy" ::: "memory");
}

/*
 * Every page of a wired buffer given `attr` (VM_WIMG_WCOMB, or VM_WIMG_USE_DEFAULT back), or with `check` only those not
 * at it (the re-assertion); returns how many pages changed, and in *found (if given) the attribute the last of them had.
 * One pmap call a page (NativeAdrenoCpu.cpp:122-124, :137-142).
 */
static uint32_t
agx_bo_attr(IOMemoryDescriptor * md, uint64_t bytes, unsigned int attr, bool check, unsigned int * found = NULL)
{
	uint32_t changed = 0;

	for (uint64_t off = 0; off < bytes; off += PAGE_SIZE) {
		IOByteCount got = 0;
		addr64_t pa = md->getPhysicalSegment(off, &got, kIOMemoryMapperNone);
		ppnum_t pn;
		unsigned int had;

		if (pa == 0 || got < PAGE_SIZE) {
			continue;
		}
		pn = (ppnum_t)atop_64(pa);
		had = pmap_cache_attributes(pn) & VM_WIMG_MASK;
		if (check && had == (attr & VM_WIMG_MASK)) {
			continue;
		}
		if (found != NULL) {
			*found = had;
		}
		pmap_set_cache_attributes(pn, attr);
		changed++;
	}
	return changed;
}

/*
 * g6b-2 diagnostic switch iceagx_wc=0|1 (default 1). 1: owned buffers as below (AGXBo: wired, write-combined and restored
 * explicitly, a separate CPU view). 0: g6b-1's buffers (c114a2b), for the A3 hand-back's comparison: pageable
 * write-combined memory of no task, the client's view that descriptor itself, no attribute call of ours, the pages' reset
 * left to XNU's reap (vm_object.c:1750-1758).
 */
static bool
agx_wc_explicit(void)
{
	static int wc = -1;

	if (wc < 0) {
		uint32_t v = 1;

		(void)PE_parse_boot_argn("iceagx_wc", &v, sizeof(v));
		wc = v != 0;
		if (!wc) {
			IOLog("agx: iceagx_wc=0: owned buffers are g6b-1's (pageable write-combined, reset by XNU at the reap)\n");
		}
	}
	return wc != 0;
}

/*
 * BUILD-684 switch iceagx_cc=0|1 (default 1): Query's flag 2, NativeAdrenoParamsOwnedCoherent (Adreno740 0e81038
 * NativeAdrenoABI.h:45). GPU runtime v2 (metal2vulkan 87a869f floor.rs SHARED_MEMORY) refuses a Vulkan device without a
 * HOST_VISIBLE|HOST_COHERENT|HOST_CACHED memory type, and Turnip offers that type only when Query reports flag 2 (UniXNU
 * fce0acb turnip-darwin-runtime-capabilities.patch hunk 1; Mesa 85fda3b tu_device.cc:1769-1780); sheng met the same refusal
 * (UniXNU-sheng #149: gpu-owned-coherent=1 gives the desktop). The flag changes two things in Turnip, nothing in the plug-in:
 * the memory type it lists, and the CPU view it asks, kIOMapCopybackCache instead of kIOMapWriteCombineCache
 * (turnip-darwin-kmd.patch :1246-1248). Its BoAlloc carries no cache wish and its BoMap always asks writeback 0 /
 * shareability 2 (:1093, :1110-1116, :1188); host imports stay the plain type (:166).
 * Unlike Adreno740 (NativeAdrenoUserClient.cpp:13, :211, :337-339: owned BOs CPU write-back and GPU write-back
 * inner-shareable once the board proved IO coherence, sheng GpuPowerProbe.cpp:1695 gpu-owned-coherent), nothing here is
 * coherent for real: the cached view asked is made write-combined by AGXBoView::makeMapping, the pages stay write-combined
 * (BoAlloc's agx_bo_attr), the GPU's PTEs stay normal non-cacheable (BoMap; hakios_iceland_gpu.c PTE_CORE, MAIR0 index 0 =
 * 0x44). No cacheable alias, nothing to snoop: v1's memory behaviour under the label "cached" (only CPU reads are slower than
 * a cache would make them). Only with iceagx_wc=1 (agx_wc_explicit): with 0 the view is the buffer's own descriptor, which
 * would honour a cached mapping of memory the GPU does not snoop.
 * CHX (G2): iceagx_cc=2 keeps the flag and, once hakios_iceland_gpu.c's coherence probe passed, makes it true (agx_cc_now below);
 * a failed or skipped probe leaves =2 as =1.
 */
static bool
agx_owned_coherent(void)
{
	static int cc = -1;

	if (cc < 0) {
		uint32_t v = 1;

		(void)PE_parse_boot_argn("iceagx_cc", &v, sizeof(v));
		cc = v != 0 && agx_wc_explicit();
		IOLog("agx: Query flag 2 (owned-coherent) %s\n", cc ? (hakios_iceland_gpu_agx_cc() & 1) ? "on: IO-coherent for real "
		    "(iceagx_cc=2, the coherence probe passed: cached CPU views, write-back pages, GPU PTEs write-back inner-shareable)" :
		    "on: cached CPU views made write-combined, GPU PTEs non-cacheable" : v != 0 ? "off (iceagx_wc=0)" : "off (iceagx_cc=0)");
	}
	return cc != 0;
}

/*
 * CHX (G2, caihong CH-G2): what the GPU half's coherence probe allowed (hakios_iceland_gpu.c cc_probe; 0 without its words or
 * without a pass, and always 0 with iceagx_wc=0). Bit 0 (iceagx_cc=2): an owned buffer made from here on is IO-coherent: its pages
 * stay write-back (no write-combine call, no walk at submissions), its CPU view is a cached one whatever a mapping asks, its GPU
 * PTEs write-back inner-shareable (as Adreno740's owned BOs once the board proved coherence, NativeAdrenoUserClient.cpp:329-338;
 * sheng gpu-owned-coherent=1, BootWatchdogPolicy.c:65-76). Bit 1 (iceagx_rosnoop=1): an import the GPU only reads, every page of it
 * ordinary write-back RAM, gets write-back inner-shareable PTEs, so the GPU's reads find the CPU's dirty lines (caihong
 * PadA750CacheRanges.inc padGpuSnoopsReadImport; today these PTEs are non-cacheable and nothing cleans the import's lines). Read
 * at each decision; the probe ends before the first client.
 */
static uint32_t
agx_cc_now(void)
{
	return agx_wc_explicit() ? hakios_iceland_gpu_agx_cc() : 0;
}

static volatile UInt32 agx_cc_counts[3];        /* CHX: owned BOs made coherent, read-only imports snooped, their pages */

/*
 * KIT3 G6, boot-arg iceagx_nolock=1 (default 0: as before): the user client without IOUserClient's default locking (initWithTask)
 * and BoMap's physical walk in one pass (one getPhysicalSegment per contiguous run, not one per page). After Thxsry/unixnu-elden
 * 66da4ff (NativeAdrenoPublish.cpp defaultLocking off; NativeAdrenoMemory.cpp "enumerate physical segments once";
 * BSD-2-Clause-Patent, written here). Its third hunk, the GX keep-alive released before a preemption switch (A830Preempt.cpp), has
 * no counterpart: our GPU half has one ring and no preemption. sheng 9a69dc2d's only default-locking use keeps it ON for its
 * ThermalLevel client (ThermalLevel.cpp:145); its GPU client has nothing to follow.
 */
static bool
agx_nolock(void)
{
	static int on = -1;

	if (on < 0) {
		uint32_t v = 0, k3 = 0;

		if (!PE_parse_boot_argn("iceagx_nolock", &v, sizeof(v)) && PE_parse_boot_argn("icekit3", &k3, sizeof(k3)) && (k3 & 32)) {
			v = 1;          /* KIT3: icekit3 bit 5 */
		}
		on = v != 0;
		if (on) {
			IOLog("agx: iceagx_nolock=1: user clients without default locking (map / unmap never wait behind WaitFence / "
			    "Submit); BoMap walks each physical run once\n");
		}
	}
	return on != 0;
}

/*
 * An import's descriptor (g6b-2 F3, as Adreno740 c0e3199 NativeAdrenoMemory.cpp:162-175): first with a memory entry of its
 * own (kIOMemoryPersistent), which references the VM object, so the owner may unmap or free its range while the GPU still
 * uses it and the object lives on until the import completes, instead of being torn down under a wired UPL (their
 * int-233..235: the owner stuck in vm_deallocate). A range no memory entry can be made of is imported plainly, as before.
 */
static volatile UInt32 agx_imports[2];  /* [0] persistent, [1] plain */

static IOMemoryDescriptor *
agx_import_range(mach_vm_address_t start, mach_vm_size_t bytes, IODirection direction, task_t task)
{
	IOMemoryDescriptor * md = IOMemoryDescriptor::withAddressRange(start, bytes, direction | kIOMemoryPersistent, task);

	if (md != NULL) {
		OSIncrementAtomic((volatile SInt32 *)&agx_imports[0]);
		return md;
	}
	md = IOMemoryDescriptor::withAddressRange(start, bytes, direction, task);
	if (md != NULL && OSIncrementAtomic((volatile SInt32 *)&agx_imports[1]) < 4) {
		IOLog("agx: an import of %llu bytes without a memory entry of its own (kIOMemoryPersistent refused)\n", bytes);
	}
	return md;
}

/*
 * The page attribute of an owned buffer, as Adreno740 c0e3199 keeps it (g6b-2, after the g6b-1 tablet run that did not
 * come back into U-Boot: G6B-1.md sections 8-9).
 *  - Allocation: wired kernel memory, default-cacheable (NativeAdrenoMemory.cpp:127-133), zeroed and its lines cleaned
 *    and invalidated (:151-152, :233), then every page made write-combined by an explicit pmap call
 *    (NativeAdrenoCpu.cpp:112-128, called at :235 from makeWriteCombined, NativeAdrenoUserClient.cpp:197), before the
 *    GPU or a client maps it (NativeAdrenoMemory.h:76-78). The pmap rewrites every mapping it tracks; on this kernel's
 *    SPTM pmap that includes the page's physical-aperture entry (pmap.c:10647-10660, the PAPT header of each page).
 *  - Each submission: a page found back at another attribute is made write-combined again (NativeAdrenoSubmit.cpp:127-131,
 *    NativeAdrenoCpu.cpp:129-146): XNU's view machinery can set a page's attribute when it populates or tears down a
 *    device-pager view (NativeAdrenoMemory.h:22-24, their int-100).
 *  - Free: after the GPU unmap and with no CPU view left (NativeAdrenoUserClient.cpp:293-303), the pages get the default
 *    attribute back by the same explicit call, before they are unwired and released (NativeAdrenoMemory.cpp:244-268).
 *    Here their lines are then cleaned and invalidated once more through the kernel's mapping, now cacheable again, so
 *    nothing a speculative fill brought in survives them (Adreno740 does none: its aperture kept a cacheable block
 *    mapping, NativeAdrenoCpu.cpp:106-111).
 * g6b-1 made them pageable write-combined memory and left the reset to XNU, when the VM object is reaped
 * (vm_object.c:1750-1758): only once its last reference goes, after the unwire, at no point the client knows.
 * The CPU view is a separate descriptor of the same physical pages (NativeAdrenoPublish.cpp:354-392), write-combined: the
 * kit and Turnip map it so (and Adreno740's kIOMapInhibitCache is VM_WIMG_IO, Device nGnRnE, over DRAM:
 * IOMemoryDescriptor.cpp:359, pmap.c:10787-10800), and a mapping asking any other mode is made write-combined
 * (AGXBoView::makeMapping). The view holds no reference on the pages: they are freed only when no mapping of the view
 * is left (BoFree, shut). An import pins the owning task's pages; its attribute is never touched, and it has no CPU view.
 */
struct AGXBo {
	uint64_t handle;                /* 0: a free slot; never reused within a connection (Turnip keys BOs by it) */
	uint64_t bytes;
	uint64_t iova;                  /* 0: not in the GPU's space */
	uint64_t from;                  /* an import's first byte in `memory` */
	IOMemoryDescriptor * memory;    /* prepared (wired) */
	IOMemoryDescriptor * view;      /* the CPU view (made at the first BoCpuMap) */
	uint32_t leases;                /* BoCpuMap's not given back */
	uint32_t fence;                 /* the last submission that named it */
	bool imported, read_only;
	bool cc;                        /* CHX (G2): an owned BO made IO-coherent (agx_cc_now bit 0 at its BoAlloc) */
	/* render1, iceagx_wcscan=2: the pages are known write-combined (no view event since a quiet walk); clean walks since */
	bool wc_clean;
	uint8_t wc_quiet;
	uint32_t meta_bytes;
	char meta[64];
	uint64_t wc_event;              /* iceagx_wcscan=2: absolute time of the last view event (map, mapping, last unmap) */
};

/*
 * render1, iceagx_wcscan=2: a view event on a buffer -- its CPU view made or leased (BoCpuMap), a mapping of it handed out
 * (clientMemoryForType), its last lease given back and the view's mappings taken down (BoCpuUnmap) -- may set its
 * pages' attribute: the view's device-pager VM object resets every page to the default (0x2, cacheable) when it is
 * reaped (vm_object.c's reap, the g6b-1 note above), which comes after the unmap, at a time nobody here sees. The
 * buffer is walked at every submission from such an event until two walks found nothing, the later one at least
 * 250 ms after the event.
 */
static inline void
agx_bo_view_event(AGXBo * bo)
{
	bo->wc_clean = false;
	bo->wc_quiet = 0;
	bo->wc_event = mach_absolute_time();
}

/* The CPU view of an owned buffer: its physical pages, write-combined by the view's own pager, whatever a mapping asks. */
class AGXBoView : public IOGeneralMemoryDescriptor
{
	OSDeclareDefaultStructors(AGXBoView);
public:
	static AGXBoView * make(IOMemoryDescriptor * backing, uint64_t bytes, bool cached = false);
	virtual IOMemoryMap * makeMapping(IOMemoryDescriptor * owner, task_t intoTask, IOVirtualAddress atAddress,
	    IOOptionBits options, IOByteCount offset, IOByteCount length) APPLE_KEXT_OVERRIDE;
	bool cached_;                   /* CHX (G2): the view of an IO-coherent BO: every mapping copyback (AGXBo::cc) */
};

OSDefineMetaClassAndStructors(AGXBoView, IOGeneralMemoryDescriptor);

AGXBoView *
AGXBoView::make(IOMemoryDescriptor * backing, uint64_t bytes, bool cached)
{
	uint32_t count = 0, cap = (uint32_t)(bytes / PAGE_SIZE) + 1;
	IOAddressRange * ranges = IONewData(IOAddressRange, cap);
	AGXBoView * view = NULL;

	if (ranges == NULL) {
		return NULL;
	}
	for (uint64_t off = 0; off < bytes; off += PAGE_SIZE) {
		IOByteCount got = 0;
		addr64_t pa = backing->getPhysicalSegment(off, &got, kIOMemoryMapperNone);

		if (pa == 0 || (pa & PAGE_MASK) || got < PAGE_SIZE) {
			count = 0;
			break;
		}
		if (count != 0 && ranges[count - 1].address + ranges[count - 1].length == pa) {
			ranges[count - 1].length += PAGE_SIZE;
		} else if (count < cap) {
			ranges[count].address = pa;
			ranges[count].length = PAGE_SIZE;
			count++;
		}
	}
	view = count != 0 ? new AGXBoView : NULL;
	/* (the cache mode of a physical descriptor is its pager's, kIOMemoryBufferCacheMask: IOMemoryDescriptor.cpp:796-807) */
	if (view != NULL && !view->initWithOptions(ranges, count, 0, NULL, (IOOptionBits)kIODirectionInOut |
	    (IOOptionBits)kIOMemoryTypePhysical64 | ((IOOptionBits)(cached ? kIOCopybackCache : kIOWriteCombineCache) <<
	    kIOMemoryBufferCacheShift), NULL)) {
		view->release();
		view = NULL;
	}
	if (view != NULL) {
		view->cached_ = cached;
	}
	IODeleteData(ranges, IOAddressRange, cap);
	return view;
}

IOMemoryMap *
AGXBoView::makeMapping(IOMemoryDescriptor * owner, task_t intoTask, IOVirtualAddress atAddress, IOOptionBits options,
    IOByteCount offset, IOByteCount length)
{
	static volatile UInt32 told;
	IOOptionBits mode = options & kIOMapCacheMask;
	IOMemoryMap * made;

	if (cached_) {
		/* CHX (G2): an IO-coherent BO's pages are write-back: every mapping copyback, so no view aliases them otherwise */
		options = (options & ~kIOMapCacheMask) | kIOMapCopybackCache;
		if ((options & kIOMap64Bit) && atAddress != 0) {
			IOMemoryMap * mapping = (IOMemoryMap *)atAddress;

			mapping->fOptions = (mapping->fOptions & ~kIOMapCacheMask) | kIOMapCopybackCache;
		}
		return IOGeneralMemoryDescriptor::makeMapping(owner, intoTask, atAddress, options, offset, length);
	}
	if (mode != kIOMapDefaultCache && mode != kIOMapWriteCombineCache) {
		/* (createMappingInTask hands the new IOMemoryMap in atAddress, kIOMap64Bit: IOMemoryDescriptor.cpp:6128-6138) */
		options = (options & ~kIOMapCacheMask) | kIOMapWriteCombineCache;
		if ((options & kIOMap64Bit) && atAddress != 0) {
			IOMemoryMap * mapping = (IOMemoryMap *)atAddress;

			mapping->fOptions = (mapping->fOptions & ~kIOMapCacheMask) | kIOMapWriteCombineCache;
		}
	}
	made = IOGeneralMemoryDescriptor::makeMapping(owner, intoTask, atAddress, options, offset, length);
	/* BUILD-684: the first view asked another mode (Turnip's cached one with Query flag 2): what the mapping became, once */
	if (mode != kIOMapDefaultCache && mode != kIOMapWriteCombineCache && OSCompareAndSwap(0, 1, &told)) {
		IOLog("agx: a CPU view asked cache mode %#x: mapped %#x (write-combined %#x)\n", (unsigned)mode,
		    made != NULL ? (unsigned)(made->getMapOptions() & kIOMapCacheMask) : ~0u, (unsigned)kIOMapWriteCombineCache);
	}
	return made;
}

/* every live connection, for the GPU's way down (agx_clients_stop); its lock is taken before any connection's own */
static IOLock * agx_clients_lock;
static class AGXDeviceUserClient * agx_clients;
static bool agx_stopping;

static IOLock *
agx_clients_lock_get(void)
{
	if (agx_clients_lock == NULL) {
		IOLock * lock = IOLockAlloc();

		if (!OSCompareAndSwapPtr(NULL, lock, (void * volatile *)&agx_clients_lock)) {
			IOLockFree(lock);
		}
	}
	return agx_clients_lock;
}

/*
 * AGXDeviceUserClient (the class name macOS's sandbox profiles admit: piano gpu-userspace.md:164-165). With the GPU up (the
 * A840's stage-6 API serving) a connection gets its own GPU space and every method of ABI v2. With no GPU it keeps g6b-0's
 * skeleton: the probe and Query answered, every other method refused with kIOReturnUnsupported, named once. Both only with
 * boot-arg iceagx_client=1.
 */
class AGXDeviceUserClient : public IOUserClient
{
	OSDeclareDefaultStructors(AGXDeviceUserClient);
	char name_[20];
	uint32_t refused_;              /* skeleton: methods refused once already, a bit each */
	task_t task_;
	IOLock * lock_;
	const AGXGpu * gpu_;            /* NULL: no GPU (the skeleton) */
	uint32_t space_;
	bool live_, closed_, stopped_;
	AGXBo * bos_;
	uint32_t cap_, count_;          /* slots, live objects; a CPU-map token is a slot's index + 1 */
	uint64_t next_;                 /* the next handle */
	uint32_t last_;                 /* this connection's last fence */
	uint32_t made_, imports_, submits_;     /* buffers made (of them imported), submissions: the line at its end */
	uint64_t ibs_;
	uint64_t look_;                 /* absolute time its submissions spent looking at its buffers' page attributes */
	/*
	 * render1 (icerender= rows, agx_render_rows; iceagx_wcscan=): the longest look of one submission and the pages looked
	 * at since the last row; the waits for a fence (WaitFence and a submission's wait_fence: count, total and how many
	 * took 9 ms or more, i.e. came by the 10 ms re-check); the values the last row saw; the walk's mode and its audit.
	 * Heap (the object), zero at birth like every other counter here.
	 */
	uint64_t lookMax_, pagesWin_, rLook_, waitAbs_, rWaitAbs_;
	uint32_t rSubs_, rIbs_, waits_, rWaits_, waitsLong_, rWaitsLong_;
	uint32_t wcscan_, audits_, missed_, missedSaid_;
	uint64_t lastAudit_;            /* render1: absolute time of the last full walk (iceagx_wcscan=1|2) */
	uint32_t queues_, qfence_[kAGXQueues];
	uint32_t said_, notes_;
	int32_t fg_, bg_;
	uint64_t ib_[kAGXMaxBuffers];
	uint32_t dw_[kAGXMaxBuffers];
	AGXDeviceUserClient * link_;
	IOReturn run(uint32_t method, const void * in, uint32_t inSize, void * out, uint32_t * outSize);
	IOReturn live(uint32_t method, const void * in, void * out);
	AGXBo * find(uint64_t handle);
	AGXBo * slot(void);
	void unmapAll(bool wait);
	bool shut(void);
	bool releaseBo(IOMemoryDescriptor * memory, IOMemoryDescriptor * view, uint64_t bytes, bool owned);
	void dropViews(IOMemoryDescriptor * memory);
	uint64_t maxBytes(void);
	int pid_;                       /* gains1 (P6): the opening process, for the memory telemetry's per-client row */
	/* render1: one fence wait of the client's (outside lock_: atomics) */
	void noteWait(uint64_t abs)
	{
		uint64_t ns = 0;

		absolutetime_to_nanoseconds(abs, &ns);
		OSAddAtomic64((SInt64)abs, (volatile SInt64 *)&waitAbs_);
		OSIncrementAtomic((volatile SInt32 *)&waits_);
		if (ns >= 9000000) {
			OSIncrementAtomic((volatile SInt32 *)&waitsLong_);
		}
	}
public:
	static void renderRows(void);
	static AGXDeviceUserClient * make(task_t task, void * securityID, UInt32 type, OSDictionary * properties);
	static void memRow(uint64_t t);
	IOReturn mount(void);
	void stop(void);
	bool isLive(void) const
	{
		return live_;
	}
	AGXDeviceUserClient * next(void) const
	{
		return link_;
	}
	virtual bool initWithTask(task_t owningTask, void * securityID, UInt32 type, OSDictionary * properties)
	APPLE_KEXT_OVERRIDE;
	virtual void free(void) APPLE_KEXT_OVERRIDE;
	virtual IOReturn clientClose(void) APPLE_KEXT_OVERRIDE;
	virtual IOReturn clientMemoryForType(UInt32 type, IOOptionBits * options, IOMemoryDescriptor ** memory) APPLE_KEXT_OVERRIDE;
	virtual IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments * arguments, IOExternalMethodDispatch * dispatch,
	    OSObject * target, void * reference) APPLE_KEXT_OVERRIDE;
};

OSDefineMetaClassAndStructors(AGXDeviceUserClient, IOUserClient);

bool
AGXDeviceUserClient::initWithTask(task_t owningTask, void * securityID, UInt32 type, OSDictionary * properties)
{
	if (!IOUserClient::initWithTask(owningTask, securityID, type, properties)) {
		return false;
	}
	bzero(name_, sizeof(name_));
	proc_selfname(name_, sizeof(name_));
	pid_ = proc_selfpid();
	refused_ = 0;
	task_ = owningTask;
	lock_ = IOLockAlloc();
	space_ = ~0u;
	fg_ = bg_ = -1;
	wcscan_ = 0;
	(void)PE_parse_boot_argn("iceagx_wcscan", &wcscan_, sizeof(wcscan_));   /* render1: see the submission's walk */
	if (agx_nolock()) {
		/*
		 * KIT3 G6, iceagx_nolock=1: no IOUserClient default locking, so IOConnectMapMemory64 / UnmapMemory64 (the family's
		 * write lock) never wait behind a WaitFence / Submit asleep in externalMethod (its read lock). This connection's state
		 * is lock_'s already: every live() case, clientMemoryForType, shut() / clientClose and stop() take it, and a wait
		 * drops it (WaitFence, Submit's wait_fence). After Thxsry/unixnu-elden 66da4ff drivers/adreno830/NativeAdrenoPublish.cpp
		 * native_adreno_new_user_client (BSD-2-Clause-Patent; one property). The family reads it when the connection opens
		 * (IOUserClient.cpp is_io_service_open_extended: kIOUserClientDefaultLockingKey present -> defaultLocking false).
		 */
		setProperty(kIOUserClientDefaultLockingKey, kOSBooleanFalse);
	}
	return lock_ != NULL;
}

/*
 * gains1 (P6, 21 Nov): the memory telemetry's GPU-client row (osfmk/arm64/hakios_memtel.c, icemem=): every live
 * connection's buffers -- owned (kernel-allocated, wired) and imported (the client's pages, wired by prepare()) --
 * summed per process, the six largest said, with the totals. Every AGX byte is wired (piano gpu-userspace.md:956:
 * ~2.3 of 5.8 GiB wired at its first desktop was GPU), so this is the prime suspect row for the login burst's spike.
 * agx_clients_lock, then each connection's lock_ TRIED (the order stop() uses); a connection busy in its own lock is
 * counted as busy, not waited for. No state of its own.
 */
void
AGXDeviceUserClient::memRow(uint64_t t)
{
	enum { kTop = 6 };
	struct {
		char name[20];
		int pid;
		uint64_t own, imp;
		uint32_t bos;
	} top[kTop];
	uint64_t own_all = 0, imp_all = 0;
	uint32_t clients = 0, busy = 0;
	char line[512];
	int at = 0;

	bzero(top, sizeof(top));
	if (agx_clients_lock == NULL) {
		return;
	}
	IOLockLock(agx_clients_lock);
	for (AGXDeviceUserClient * c = agx_clients; c != NULL; c = c->link_) {
		uint64_t own = 0, imp = 0;
		uint32_t bos = 0;

		clients++;
		if (!IOLockTryLock(c->lock_)) {
			busy++;
			continue;
		}
		for (uint32_t i = 0; i < c->cap_; i++) {
			if (c->bos_[i].handle == 0 || c->bos_[i].memory == NULL) {
				continue;
			}
			bos++;
			if (c->bos_[i].imported) {
				imp += c->bos_[i].bytes;
			} else {
				own += c->bos_[i].bytes;
			}
		}
		IOLockUnlock(c->lock_);
		own_all += own;
		imp_all += imp;
		for (int k = 0; k < kTop; k++) {
			if (own + imp > top[k].own + top[k].imp) {
				memmove(&top[k + 1], &top[k], (kTop - 1 - k) * sizeof(top[0]));
				strlcpy(top[k].name, c->name_, sizeof(top[k].name));
				top[k].pid = c->pid_;
				top[k].own = own;
				top[k].imp = imp;
				top[k].bos = bos;
				break;
			}
		}
	}
	IOLockUnlock(agx_clients_lock);
	if (clients == 0) {
		return;
	}
	for (int k = 0; k < kTop && top[k].own + top[k].imp != 0 && at < (int)sizeof(line) - 80; k++) {
		at += snprintf(line + at, sizeof(line) - at, "%s%s(%d) %llu+%llu/%u", k ? ", " : "", top[k].name, top[k].pid,
		    top[k].own >> 20, top[k].imp >> 20, top[k].bos);
	}
	if (at == 0) {
		strlcpy(line, "none holds buffers", sizeof(line));
	}
	IOLog("icemem: t=%llu gpu clients %u (%u busy), own %llu MB + imported %llu MB; by process MB own+imported/bos: %s\n", t,
	    clients, busy, own_all >> 20, imp_all >> 20, line);
}

extern "C" void agx_mem_row(uint64_t t);
extern "C" void
agx_mem_row(uint64_t t)
{
	AGXDeviceUserClient::memRow(t);
}

/*
 * render1 (21 Nov), icerender=<s> (osfmk/arm64/hakios_memtel.c calls this every s seconds): one row per GPU client that
 * submitted or waited since the last row -- submissions and IBs, the time the submissions spent walking page attributes
 * (total, longest one, pages a submission), the fence waits (count, mean, the share that came by the 10 ms re-check),
 * the buffers (owned with a CPU view / owned / imported, MB) and the largest one with its metadata text -- and one
 * summary row. The question: where a frame's time goes in the kernel for WindowServer and the clients that draw.
 * agx_clients_lock, then each lock_ TRIED, as memRow. No state outside the connections.
 */
void
AGXDeviceUserClient::renderRows(void)
{
	uint32_t clients = 0, quiet = 0, busy = 0;

	if (agx_clients_lock == NULL) {
		return;
	}
	IOLockLock(agx_clients_lock);
	for (AGXDeviceUserClient * c = agx_clients; c != NULL; c = c->link_) {
		uint64_t own = 0, imp = 0, viewed = 0, big = 0, look_us = 0, max_us = 0, wait_us = 0;
		uint32_t bos = 0, views = 0, subs, waits, longw, ibs;
		char meta[24] = "";

		clients++;
		if (!IOLockTryLock(c->lock_)) {
			busy++;
			continue;
		}
		subs = c->submits_ - c->rSubs_;
		ibs = (uint32_t)c->ibs_ - c->rIbs_;
		waits = c->waits_ - c->rWaits_;
		longw = c->waitsLong_ - c->rWaitsLong_;
		absolutetime_to_nanoseconds(c->look_ - c->rLook_, &look_us);
		absolutetime_to_nanoseconds(c->lookMax_, &max_us);
		absolutetime_to_nanoseconds(c->waitAbs_ - c->rWaitAbs_, &wait_us);
		look_us /= 1000;
		max_us /= 1000;
		wait_us /= 1000;
		const uint64_t pages = c->pagesWin_;
		c->rSubs_ = c->submits_;
		c->rIbs_ = (uint32_t)c->ibs_;
		c->rWaits_ = c->waits_;
		c->rWaitsLong_ = c->waitsLong_;
		c->rLook_ = c->look_;
		c->rWaitAbs_ = c->waitAbs_;
		c->lookMax_ = 0;
		c->pagesWin_ = 0;
		for (uint32_t i = 0; i < c->cap_; i++) {
			const AGXBo * b = &c->bos_[i];

			if (b->handle == 0 || b->memory == NULL) {
				continue;
			}
			bos++;
			if (b->imported) {
				imp += b->bytes;
			} else {
				own += b->bytes;
				if (b->view != NULL) {
					views++;
					viewed += b->bytes;
				}
			}
			if (b->bytes > big) {
				big = b->bytes;
				snprintf(meta, sizeof(meta), "%.*s", (int)(b->meta_bytes < sizeof(meta) - 1 ? b->meta_bytes :
				    sizeof(meta) - 1), b->meta);
				for (char * m = meta; *m != 0; m++) {
					*m = (*m < 0x20 || *m > 0x7e) ? '.' : *m;
				}
			}
		}
		const uint32_t missed = c->missed_, audits = c->audits_;
		const uint32_t mode = c->wcscan_;
		IOLockUnlock(c->lock_);
		/* (name_ and pid_ are set once at birth; the connection stays linked while agx_clients_lock is held) */
		if (subs != 0 || waits != 0) {
			IOLog("icerender: agx %s(%d): %u subs %u IBs; walk %llu us (max %llu, %llu pages a sub%s, audits %u missed %u); "
			    "waits %u (%llu us mean, %u >= 9 ms)\n", c->name_, c->pid_, subs, ibs, look_us, max_us,
			    subs ? pages / subs : 0, mode == 1 ? ", viewed only" : mode == 2 ? ", per-BO state" : "", audits, missed,
			    waits, waits ? wait_us / waits : 0, longw);
		} else {
			quiet++;
		}
		/* the buffers of a client that drew, and of a quiet one that holds 32 MB or more (the RAM question) */
		if (subs != 0 || waits != 0 || own + imp >= (32ull << 20)) {
			IOLog("icerender: agx %s(%d): bos %u: viewed %u = %llu MB of own %llu MB, imported %llu MB; largest %llu KB "
			    "'%s'\n", c->name_, c->pid_, bos, views, viewed >> 20, own >> 20, imp >> 20, big >> 10, meta);
		}
	}
	IOLockUnlock(agx_clients_lock);
	if (clients != 0) {
		IOLog("icerender: agx clients %u: %u quiet, %u busy (not read)\n", clients, quiet, busy);
	}
}

extern "C" void agx_render_rows(void);
extern "C" void
agx_render_rows(void)
{
	AGXDeviceUserClient::renderRows();
}

AGXDeviceUserClient *
AGXDeviceUserClient::make(task_t task, void * securityID, UInt32 type, OSDictionary * properties)
{
	AGXDeviceUserClient * uc = new AGXDeviceUserClient;

	if (uc != NULL && !uc->initWithTask(task, securityID, type, properties)) {
		OSSafeReleaseNULL(uc);
	}
	return uc;
}

/*
 * The connection's GPU: the A840's when its API serves, the stand-in for the self-test's own kernel connections under
 * iceagx_selftest=3, else none (the skeleton). A GPU space each (the kit has 32 on macOS, ASID 2..33); none free: refused busy, as
 * Adreno740's mount (NativeAdrenoPublish.cpp:464-531, 1224) and piano's slots (gpu-userspace.md:226).
 */
IOReturn
AGXDeviceUserClient::mount(void)
{
	IOReturn r = kIOReturnSuccess;

	if (agx_clients_lock_get() == NULL) {
		return kIOReturnNoMemory;
	}
	IOLockLock(agx_clients_lock);
	if (agx_a840.up()) {
		gpu_ = &agx_a840;
	} else if (agx_soft_on && task_ == kernel_task) {
		gpu_ = &agx_softgpu;
	}
	if (gpu_ != NULL) {
		if (agx_stopping) {
			r = kIOReturnNotReady;
		} else if (gpu_->space_create(&space_) != 0) {
			r = kIOReturnBusy;
		} else {
			bos_ = IONewZero(AGXBo, 64);
			cap_ = bos_ != NULL ? 64 : 0;
			if (bos_ == NULL) {
				gpu_->space_destroy(space_);
				r = kIOReturnNoMemory;
			}
		}
		if (r == kIOReturnSuccess) {
			next_ = 1;
			queues_ = 1;
			live_ = true;
			link_ = agx_clients;
			agx_clients = this;
		}
	}
	IOLockUnlock(agx_clients_lock);
	return r;
}

uint64_t
AGXDeviceUserClient::maxBytes(void)
{
	uint32_t chip;
	uint64_t base, trap, start, size;

	gpu_->facts(&chip, &base, &trap, &start, &size);
	/* the window, as UniXNU (NativeAdrenoUserClient.h:53-54), at most 4 GiB less a page (piano gpu-userspace.md:760) */
	return size < 0xfffff000ull ? size : 0xfffff000ull;
}

AGXBo *
AGXDeviceUserClient::find(uint64_t handle)
{
	for (uint32_t i = 0; handle != 0 && i < cap_; i++) {
		if (bos_[i].handle == handle) {
			return &bos_[i];
		}
	}
	return NULL;
}

/* a free slot, the table grown when full (lock_ held) */
AGXBo *
AGXDeviceUserClient::slot(void)
{
	for (uint32_t i = 0; i < cap_; i++) {
		if (bos_[i].handle == 0) {
			return &bos_[i];
		}
	}
	if (cap_ >= 0x100000) {
		return NULL;
	}
	AGXBo * made = IONewZero(AGXBo, 2 * cap_);
	if (made == NULL) {
		return NULL;
	}
	memcpy(made, bos_, cap_ * sizeof(AGXBo));
	IODelete(bos_, AGXBo, cap_);
	bos_ = made;
	cap_ *= 2;
	return &bos_[cap_ / 2];
}

/* this connection's views of one buffer taken down (Adreno740 NativeAdrenoPublish.cpp:532-555; never with lock_ held) */
void
AGXDeviceUserClient::dropViews(IOMemoryDescriptor * memory)
{
	IOMemoryMap * map;

	while ((map = removeMappingForDescriptor(memory)) != NULL) {
		map->release();
	}
}

/*
 * A buffer's memory given back (never with lock_ held; the GPU no longer maps it): its CPU view's mappings in this
 * connection taken down first. If a mapping of the view is still alive elsewhere (a reference the view holds for each
 * IOMemoryMap), the pages are kept for good rather than freed under a PTE (Adreno740 NativeAdrenoPublish.cpp:388-395).
 * An owned buffer's pages then get the default attribute back while still wired (c0e3199 NativeAdrenoMemory.cpp:244-249),
 * their lines are cleaned and invalidated through the now cacheable kernel mapping, and only then are they unwired and
 * released (:258-268).
 */
bool
AGXDeviceUserClient::releaseBo(IOMemoryDescriptor * memory, IOMemoryDescriptor * view, uint64_t bytes, bool owned)
{
	if (view != NULL) {
		dropViews(view);
		if (view != memory && view->getRetainCount() > 1) {
			static volatile SInt32 kept;    /* PUD-G3 (pudding 7a9ecefe): a client can make this one in a loop */

			if (hakios_iceland_gpu_say_nth((uint32_t)OSIncrementAtomic(&kept) + 1)) {
				IOLog("agx: %s: a CPU view of %llu bytes is still mapped: its pages are kept\n", name_, bytes);
			}
			return false;
		}
		view->release();
	}
	if (owned && agx_wc_explicit()) {
		IOBufferMemoryDescriptor * b = OSDynamicCast(IOBufferMemoryDescriptor, memory);

		(void)agx_bo_attr(memory, round_page_64(bytes), VM_WIMG_USE_DEFAULT, false);
		if (b != NULL && b->getBytesNoCopy() != NULL) {
			agx_push(b->getBytesNoCopy(), (size_t)round_page_64(bytes));   /* (no line of it outlives it) */
		}
	}
	memory->complete();
	memory->release();
	return true;
}

/*
 * Every buffer out of the GPU's space and the space given back (lock_ held): after this connection's last fence, waited up
 * to 2 s when `wait`. A fence that never comes (a hang) leaves the buffers mapped and wired and the space kept: nothing the
 * GPU may still touch goes back to the VM (Adreno740 clientClose, NativeAdrenoPublish.cpp:577-583).
 */
void
AGXDeviceUserClient::unmapAll(bool wait)
{
	bool idle;

	if (stopped_ || gpu_ == NULL) {
		return;
	}
	if (made_ != 0 || submits_ != 0) {
		uint64_t ns = 0;

		/* what the process did with the GPU, once, where the connection gives it back (a close, or the GPU's way down) */
		absolutetime_to_nanoseconds(look_, &ns);
		IOLog("agx: %s: used space %u: %u buffers made (%u imported), %u submissions (%llu IBs; %llu us looking at page "
		    "attributes), last fence %u\n", name_, space_, made_, imports_, submits_, ibs_, ns / 1000, last_);
	}
	if (wait && last_ != 0 && !gpu_->done(last_)) {
		(void)gpu_->wait(last_, 2000);
	}
	idle = last_ == 0 || gpu_->done(last_);
	for (uint32_t i = 0; idle && i < cap_; i++) {
		if (bos_[i].handle != 0 && bos_[i].iova != 0) {
			if (gpu_->unmap(space_, bos_[i].iova, bos_[i].bytes) != 0 && hakios_iceland_gpu_tlbkeep()) {
				/*
				 * PUD-G2 (pudding fc83e188), icegpu_tlbkeep=1: the TLB did not say it had forgotten them: the
				 * pages stay the GPU's (leaked on purpose, wired), not given back with the rest at shut()
				 */
				IOLog("agx: %s: BO %llu (%llu bytes at %#llx): the unmap's TLB sync did not finish: its pages are kept "
				    "(icegpu_tlbkeep)\n", name_, bos_[i].handle, bos_[i].bytes, bos_[i].iova);
				bos_[i].memory = NULL;
				bos_[i].view = NULL;
			}
			bos_[i].iova = 0;
		}
	}
	if (idle) {
		gpu_->space_destroy(space_);
	} else {
		IOLog("agx: %s: fence %u never came: its buffers and GPU space are kept\n", name_, last_);
		for (uint32_t i = 0; i < cap_; i++) {
			bos_[i].memory = NULL;  /* (leaked on purpose: wired, still in the GPU's tables) */
			bos_[i].view = NULL;
			bos_[i].handle = 0;
		}
		count_ = 0;
	}
	stopped_ = true;
}

/* the GPU's way down (agx_clients_lock held): this connection gives the GPU back now; its calls answer not ready from here */
void
AGXDeviceUserClient::stop(void)
{
	IOLockLock(lock_);
	if (live_ && !closed_) {
		unmapAll(true);
	}
	IOLockUnlock(lock_);
}

/* the connection's end, once (close, or free without one): its GPU state given back, its buffers released, unlisted */
bool
AGXDeviceUserClient::shut(void)
{
	AGXBo * gone = NULL;
	uint32_t n = 0, cap = 0;

	IOLockLock(lock_);
	if (closed_) {
		IOLockUnlock(lock_);
		return false;
	}
	closed_ = true;
	if (live_) {
		unmapAll(true);
		cap = cap_;
		gone = cap != 0 ? IONewZero(AGXBo, cap) : NULL;
		for (uint32_t i = 0; i < cap_; i++) {
			if (bos_[i].handle != 0 && bos_[i].memory != NULL && gone != NULL) {
				gone[n++] = bos_[i];
			}
			if (gone != NULL) {
				bzero(&bos_[i], sizeof(bos_[i]));
			}
		}
		count_ = 0;
	}
	IOLockUnlock(lock_);
	for (uint32_t i = 0; i < n; i++) {
		(void)releaseBo(gone[i].memory, gone[i].view, gone[i].bytes, !gone[i].imported);
	}
	if (gone != NULL) {
		IODelete(gone, AGXBo, cap);
	}
	if (live_) {
		IOLockLock(agx_clients_lock);
		for (AGXDeviceUserClient ** at = &agx_clients; *at != NULL; at = &(*at)->link_) {
			if (*at == this) {
				*at = link_;
				break;
			}
		}
		IOLockUnlock(agx_clients_lock);
	}
	return true;
}

IOReturn
AGXDeviceUserClient::clientClose(void)
{
	if (lock_ == NULL || !shut()) {
		return kIOReturnNotOpen;        /* (a second close: refused, nothing done) */
	}
	if (getProvider() != NULL) {
		terminate();
	}
	return kIOReturnSuccess;
}

void
AGXDeviceUserClient::free(void)
{
	if (lock_ != NULL) {
		(void)shut();                   /* (released without a close: given back here) */
	}
	if (bos_ != NULL) {
		/* (closed: every slot is empty; never opened past mount: nothing was made) */
		IODelete(bos_, AGXBo, cap_);
		bos_ = NULL;
	}
	if (lock_ != NULL) {
		IOLockFree(lock_);
		lock_ = NULL;
	}
	IOUserClient::free();
}

/* a CPU-map token's buffer for IOConnectMapMemory64 (and its unmap): only while a BoCpuMap lease is held */
IOReturn
AGXDeviceUserClient::clientMemoryForType(UInt32 type, IOOptionBits * options, IOMemoryDescriptor ** memory)
{
	IOReturn r = kIOReturnNotFound;

	if (memory == NULL || options == NULL) {
		return kIOReturnBadArgument;
	}
	*memory = NULL;
	if (!live_) {
		return kIOReturnUnsupported;
	}
	IOLockLock(lock_);
	if (closed_) {
		r = kIOReturnNotReady;
	} else if (type != 0 && type <= cap_ && bos_[type - 1].handle != 0 && !bos_[type - 1].imported &&
	    bos_[type - 1].leases != 0 && bos_[type - 1].view != NULL) {
		/* the CPU view (made at BoCpuMap), one descriptor per token so that an unmap finds its mapping (kIOMapReference) */
		agx_bo_view_event(&bos_[type - 1]);     /* render1: a mapping of the view is coming */
		bos_[type - 1].view->retain();
		*memory = bos_[type - 1].view;
		*options = 0;                   /* the view's own mode, write-combined (any other is made so: AGXBoView) */
		r = kIOReturnSuccess;
	}
	IOLockUnlock(lock_);
	return r;
}

IOReturn
AGXDeviceUserClient::run(uint32_t method, const void * in, uint32_t inSize, void * out, uint32_t * outSize)
{
	if (closed_) {
		return kIOReturnNotReady;
	}
	if (live_) {
		IOReturn r;

		/* exact records both ways; an unknown method is unsupported (NativeAdrenoUserClient.cpp:562-565) */
		if (method < 1 || method > kAGXMethods) {
			return kIOReturnUnsupported;
		}
		if (inSize != agx_in[method] || *outSize != agx_out[method] || (agx_in[method] != 0 && in == NULL) ||
		    (agx_out[method] != 0 && out == NULL)) {
			return kIOReturnBadArgument;
		}
		r = live(method, in, out);
		if (r == kIOReturnSuccess) {
			*outSize = agx_out[method];
		}
		return r;
	}
	/* no GPU: g6b-0's skeleton, unchanged */
	if (method < 1 || method > kAGXMethods || inSize != agx_in[method] || *outSize < agx_out[method] ||
	    (agx_in[method] != 0 && in == NULL) || (agx_out[method] != 0 && out == NULL)) {
		return kIOReturnBadArgument;
	}
	if (method == mQuery) {
		AGXAbiParams p = { .abi_version = kAGXAbiVersion, .input_bits = 48, .output_bits = 36, .flags = 0,
			           .max_bo_bytes = 256ULL << 20 };

		memcpy(out, &p, sizeof(p));
		*outSize = sizeof(p);
		IOLog("agx: %s: Query: ABI v2 (skeleton)\n", name_);
		return kIOReturnSuccess;
	}
	if (!(refused_ & (1u << method))) {
		refused_ |= 1u << method;
		IOLog("agx: %s: method %u refused (skeleton)\n", name_, method);
	}
	return kIOReturnUnsupported;
}

/*
 * The methods over the GPU half (in and out are exact records, checked). Answers as Adreno740's NativeAdrenoUserClient
 * (a8fa18f .cpp:203-784) and as Turnip's darwin backend reads them (UniXNU 9248bdac patches/mesa/turnip-darwin-kmd.patch).
 */
IOReturn
AGXDeviceUserClient::live(uint32_t method, const void * in, void * out)
{
	IOReturn r = kIOReturnSuccess;
	AGXBo * bo;

	switch (method) {
	case mQuery: {
		/* the space's input range is the SMMU bank's 39 bits, its output 36 (hakios_iceland_gpu.c TCR_39 / TCR2_36) */
		AGXAbiParams p = { kAGXAbiVersion, 39, 36, kAGXParamsHostImport | (agx_owned_coherent() ? kAGXParamsOwnedCoherent : 0u),
			           maxBytes() };

		memcpy(out, &p, sizeof(p));
		return kIOReturnSuccess;
	}
	case mGetDeviceInfo: {
		AGXAbiDeviceInfo d;

		bzero(&d, sizeof(d));
		gpu_->facts(&d.chip_id, &d.gmem_base, &d.uche_trap_base, &d.va_start, &d.va_size);
		/* Linux a2e1ea44d3c3: GMEM 18 MiB (a8xx_catalog.c:1062-1069); kaanapali's UBWC 6.0, highest bank bit 16
		 * (drivers/soc/qcom/ubwc_config.c:81-83, 123); swizzle levels 2+3 and the 8-channel macrotile, as Fedora's msm
		 * reports them (the kit's GET_PARAM answers, hakios_iceland_gpu.c ice_gpu_parameter) */
		d.gmem_bytes = 18u << 20;
		d.highest_bank_bit = 16;
		d.ubwc_swizzle = 6;
		d.macrotile_mode = 1;
		d.ubwc_version = 6;
		d.flags = kAGXDeviceClientIova;
		if (d.chip_id == 0) {
			return kIOReturnNotReady;
		}
		memcpy(out, &d, sizeof(d));
		return kIOReturnSuccess;
	}
	case mGetStatus:
		/* no fault or suspend counter in the kit yet (its interrupt mask is the fences' only): "no counters", which Turnip
		 * accepts (turnip-darwin-kmd.patch :1745; piano gpu-userspace.md:190) */
		return kIOReturnUnsupported;
	case mSetMetadata: {
		const AGXAbiMetadata * m = (const AGXAbiMetadata *)in;
		char line[65];
		uint32_t n = m->bytes < 64 ? m->bytes : 64;

		/* the userland GPU test reports its result this way, text first, handle second (AdrenoMetal c1351337
		 * NativeAdrenoUserTest.h:104-113, Adreno740 NativeAdrenoPublish.cpp:755-764): the first 16 lines go to the log */
		if (said_ < 16) {
			said_++;
			for (uint32_t i = 0; i < n; i++) {
				line[i] = m->text[i] >= 0x20 && m->text[i] < 0x7f ? m->text[i] : '.';
			}
			line[n] = 0;
			IOLog("agx: %s says \"%s\"\n", name_, line);
		}
		break;
	}
	case mSetPriority: {
		const AGXAbiPriority * p = (const AGXAbiPriority *)in;

		/* MTLGPUPriority 0..5, 3 (disabled) refused in the foreground (NativeAdrenoUserClient.cpp:397-400); one ring here */
		if (p->foreground > 5 || p->background > 5 || p->foreground == 3) {
			return kIOReturnBadArgument;
		}
		break;
	}
	case mNote: {
		const AGXAbiNote * note = (const AGXAbiNote *)in;

		if ((note->kind != 1 && note->kind != 2) || note->count > 30) {
			return kIOReturnBadArgument;
		}
		OSIncrementAtomic((volatile SInt32 *)&notes_);
		return kIOReturnSuccess;
	}
	case mBoAlloc: {
		const AGXAbiBoAlloc * a = (const AGXAbiBoAlloc *)in;
		IOBufferMemoryDescriptor * md;
		const bool cc = (agx_cc_now() & 1) != 0;        /* CHX (G2): IO-coherent: the pages stay write-back */

		if (a->bytes == 0 || (a->bytes & 4095) || a->bytes > maxBytes() || a->align_log2 < 12 || a->align_log2 > 24 ||
		    a->contiguous > 1) {
			return kIOReturnBadArgument;
		}
		if (a->contiguous) {
			return kIOReturnUnsupported;    /* (one physical span: not offered; Turnip asks contiguous 0, kmd patch :1093) */
		}
		/* made before the lock (Adreno740 NativeAdrenoPublish.cpp:840-842): wired kernel memory, default-cacheable, below the
		 * SMMU's 36-bit output, zeroed, its lines cleaned and invalidated, then write-combined before anything else maps it
		 * (c0e3199 NativeAdrenoMemory.cpp:127-152, :228-237; the attribute: above AGXBo) */
		if (!agx_wc_explicit()) {
			/* iceagx_wc=0: g6b-1's (c114a2b): pageable write-combined memory, zeroed through a passing kernel view */
			IOMemoryMap * passing = NULL;

			md = IOBufferMemoryDescriptor::inTaskWithOptions(NULL, kIODirectionInOut | kIOMemoryPageable |
			    kIOMapWriteCombineCache, (vm_size_t)round_page_64(a->bytes), PAGE_SIZE);
			if (md != NULL && md->prepare() != kIOReturnSuccess) {
				OSSafeReleaseNULL(md);
			}
			if (md != NULL && (passing = md->map(kIOMapAnywhere | kIOMapDefaultCache)) == NULL) {
				md->complete();
				OSSafeReleaseNULL(md);
			}
			if (md == NULL) {
				return kIOReturnNoMemory;
			}
			bzero((void *)passing->getVirtualAddress(), (size_t)round_page_64(a->bytes));
			agx_push((const void *)passing->getVirtualAddress(), (size_t)round_page_64(a->bytes));
			passing->release();
		} else {
			md = IOBufferMemoryDescriptor::inTaskWithPhysicalMask(kernel_task, kIODirectionInOut | kIOMemoryMapperNone,
			    (vm_size_t)round_page_64(a->bytes), ((1ull << 36) - 1) & ~(uint64_t)PAGE_MASK);
			if (md != NULL && md->prepare() != kIOReturnSuccess) {
				OSSafeReleaseNULL(md);
			}
			if (md == NULL || md->getBytesNoCopy() == NULL) {
				if (md != NULL) {
					md->complete();
					md->release();
				}
				return kIOReturnNoMemory;
			}
			bzero(md->getBytesNoCopy(), (size_t)round_page_64(a->bytes));
			agx_push(md->getBytesNoCopy(), (size_t)round_page_64(a->bytes));
			if (!cc) {
				(void)agx_bo_attr(md, round_page_64(a->bytes), VM_WIMG_WCOMB, false);
			} else if (OSIncrementAtomic((volatile SInt32 *)&agx_cc_counts[0]) == 0) {
				IOLog("agx: %s: the first IO-coherent owned buffer (%llu bytes): pages write-back, CPU view copyback, GPU PTEs "
				    "write-back inner-shareable, no write-combine walk (iceagx_cc=2, the probe passed)\n", name_, a->bytes);
			}
		}
		IOLockLock(lock_);
		bo = closed_ || stopped_ ? NULL : slot();
		if (bo != NULL) {
			bo->handle = next_++;
			bo->bytes = a->bytes;
			bo->memory = md;
			bo->cc = cc && agx_wc_explicit();
			count_++;
			made_++;
			((AGXAbiHandle *)out)->handle = bo->handle;
		}
		IOLockUnlock(lock_);
		if (bo == NULL) {
			(void)releaseBo(md, NULL, a->bytes, true);
			return closed_ || stopped_ ? kIOReturnNotReady : kIOReturnNoMemory;
		}
		return kIOReturnSuccess;
	}
	case mBoImport: {
		const AGXAbiBoImport * i = (const AGXAbiBoImport *)in;
		mach_vm_address_t start = trunc_page_64(i->address), end = round_page_64(i->address + i->bytes);
		IOMemoryDescriptor * md;
		bool read_only = false;

		if (i->address == 0 || ((i->address | i->bytes) & 4095) || i->bytes == 0 || i->bytes > maxBytes() ||
		    end <= start) {
			return kIOReturnBadArgument;
		}
		/* the owning task's own pages (RedwoodGPU.cpp hostBuffer's way; NativeAdrenoABI.h:56-62); read-only ones read only */
		md = agx_import_range(start, end - start, kIODirectionInOut, task_);
		if (md != NULL && md->prepare() != kIOReturnSuccess) {
			OSSafeReleaseNULL(md);
			md = agx_import_range(start, end - start, kIODirectionOut, task_);
			read_only = true;
			if (md != NULL && md->prepare() != kIOReturnSuccess) {
				OSSafeReleaseNULL(md);
			}
		}
		if (md == NULL) {
			return kIOReturnVMError;
		}
		IOLockLock(lock_);
		bo = closed_ || stopped_ ? NULL : slot();
		if (bo != NULL) {
			bo->handle = next_++;
			bo->bytes = i->bytes;
			bo->from = i->address - start;
			bo->memory = md;
			bo->imported = true;
			bo->read_only = read_only;
			count_++;
			made_++;
			imports_++;
			((AGXAbiHandle *)out)->handle = bo->handle;
		}
		IOLockUnlock(lock_);
		if (bo == NULL) {
			md->complete();
			md->release();
			return closed_ || stopped_ ? kIOReturnNotReady : kIOReturnNoMemory;
		}
		return kIOReturnSuccess;
	}
	case mWaitFence: {
		const AGXAbiWaitFence * w = (const AGXAbiWaitFence *)in;
		uint32_t f = (uint32_t)w->fence, ms;

		if (w->fence == 0 || w->fence > 0xffffffffull) {
			return kIOReturnBadArgument;
		}
		IOLockLock(lock_);
		r = closed_ || stopped_ ? kIOReturnNotReady : last_ == 0 || (int32_t)(f - last_) > 0 ? kIOReturnBadArgument :
		    kIOReturnSuccess;
		IOLockUnlock(lock_);
		if (r != kIOReturnSuccess || gpu_->done(f)) {
			return r;
		}
		/* outside the lock (NativeAdrenoPublish.cpp:770-778); Turnip asks in slices of at most 100 ms (kmd patch :537-543) */
		ms = w->timeout_ns == 0 ? 0 : w->timeout_ns >= 0xffffffffull * 1000000 ? 0xffffffffu :
		    (uint32_t)((w->timeout_ns + 999999) / 1000000);
		{
			/* render1: how long the client stood here (icerender= rows) */
			const uint64_t began = mach_absolute_time();
			const int k = gpu_->wait(f, ms);

			noteWait(mach_absolute_time() - began);
			if (k == 0) {
				return kIOReturnSuccess;
			}
		}
		return gpu_->up() ? kIOReturnTimeout : kIOReturnNotReady;
	}
	case mGetTimestamp: {
		uint64_t t = gpu_->up() ? gpu_->ticks() : 0;

		if (t == 0) {
			return kIOReturnNotReady;
		}
		((AGXAbiU64 *)out)->value = t;
		return kIOReturnSuccess;
	}
	default:
		break;
	}

	/* the rest: the connection's own objects, under its lock */
	IOMemoryDescriptor * drop = NULL;
	IOMemoryDescriptor * freed = NULL, * freedView = NULL;
	uint64_t freedBytes = 0;
	bool freedOwned = false;

	IOLockLock(lock_);
	if (closed_ || (stopped_ && method != mBoFree && method != mBoCpuUnmap)) {
		IOLockUnlock(lock_);
		return kIOReturnNotReady;
	}
	switch (method) {
	case mSetMetadata: {
		const AGXAbiMetadata * m = (const AGXAbiMetadata *)in;

		if (m->reserved != 0 || m->bytes > 64) {
			r = kIOReturnBadArgument;
		} else if ((bo = find(m->handle)) == NULL) {
			r = kIOReturnBadArgument;
		} else {
			memcpy(bo->meta, m->text, m->bytes);
			bo->meta_bytes = m->bytes;
		}
		break;
	}
	case mGetMetadata: {
		const AGXAbiMetadata * m = (const AGXAbiMetadata *)in;
		AGXAbiMetadata reply;

		if (m->reserved != 0 || m->bytes > 64 || (bo = find(m->handle)) == NULL || m->bytes < bo->meta_bytes) {
			r = kIOReturnBadArgument;
		} else {
			bzero(&reply, sizeof(reply));
			reply.handle = bo->handle;
			reply.bytes = bo->meta_bytes;
			memcpy(reply.text, bo->meta, bo->meta_bytes);
			memcpy(out, &reply, sizeof(reply));
		}
		break;
	}
	case mSetPriority: {
		const AGXAbiPriority * p = (const AGXAbiPriority *)in;

		fg_ = (int32_t)p->foreground;
		bg_ = (int32_t)p->background;
		break;
	}
	case mCreateQueue: {
		uint32_t q = 1;

		if (((const AGXAbiU64 *)in)->value != 0) {
			r = kIOReturnBadArgument;
			break;
		}
		while (q < kAGXQueues && (queues_ & (1u << q))) {
			q++;
		}
		if (q == kAGXQueues) {
			r = kIOReturnNoResources;
		} else {
			queues_ |= 1u << q;
			qfence_[q] = 0;
			((AGXAbiU64 *)out)->value = q;
		}
		break;
	}
	case mCloseQueue: {
		uint64_t q = ((const AGXAbiU64 *)in)->value;

		if (q == 0 || q >= kAGXQueues || !(queues_ & (1u << q))) {
			r = kIOReturnBadArgument;
		} else if (qfence_[q] != 0 && !gpu_->done(qfence_[q])) {
			r = kIOReturnBusy;      /* (a queue is drained by its caller first: NativeAdrenoUserClient.cpp:739-741) */
		} else {
			queues_ &= ~(1u << q);
		}
		break;
	}
	case mBoMap: {
		const AGXAbiBoMap * m = (const AGXAbiBoMap *)in;
		uint32_t chip, pages;
		uint64_t base, trap, start, size, end, * pa;
		bool ro;

		if (!(m->permissions & 1) || (m->permissions & ~3u) || m->writeback > 1 || (m->shareability != 2 &&
		    m->shareability != 3) || m->reserved != 0 || (m->iova & 4095)) {
			r = kIOReturnBadArgument;
			break;
		}
		if ((bo = find(m->handle)) == NULL) {
			r = kIOReturnBadArgument;
			break;
		}
		if (bo->iova != 0) {
			r = kIOReturnBusy;
			break;
		}
		/*
		 * kit2 g-gpu (Adreno740 2962e289's class, MIT: a failed map on a connection without an address space read through
		 * the null space and panicked): a connection here has a space from mount() until stop() (stopped_, refused above
		 * this switch); the GPU half re-checks the space under its own lock (hakios_iceland_gpu.c space_map / unmap /
		 * submit_ex) and the hang restart keeps every space. This answers "not ready" if one is ever missing anyway.
		 */
		if (space_ == ~0u) {
			r = kIOReturnNotReady;
			break;
		}
		gpu_->facts(&chip, &base, &trap, &start, &size);
		end = m->iova + bo->bytes;
		if (m->iova < start || end < m->iova || end > start + size) {
			r = kIOReturnBadArgument;
			break;
		}
		for (uint32_t i = 0; i < cap_ && r == kIOReturnSuccess; i++) {
			if (bos_[i].handle != 0 && bos_[i].iova != 0 && m->iova < bos_[i].iova + bos_[i].bytes && bos_[i].iova < end) {
				r = kIOReturnBadArgument;       /* (the client's addresses must not overlap: one PTE each) */
			}
		}
		if (r != kIOReturnSuccess) {
			break;
		}
		pages = (uint32_t)(bo->bytes / 4096);
		pa = IONewData(uint64_t, pages);
		if (pa == NULL) {
			r = kIOReturnNoMemory;
			break;
		}
		for (uint32_t i = 0; i < pages && r == kIOReturnSuccess; i++) {
			IOByteCount got = 0;

			pa[i] = bo->memory->getPhysicalSegment(bo->from + 4096ull * i, &got, kIOMemoryMapperNone);
			if (pa[i] == 0 || (pa[i] & 4095) || (pa[i] >> 36) != 0) {
				r = kIOReturnNoResources;       /* (outside the SMMU's 36-bit output) */
			} else if (agx_nolock()) {
				/* KIT3 G6: the rest of this contiguous run filled from the one lookup (elden 66da4ff's one-pass walk) */
				for (uint64_t at = 4096; at + 4096 <= got && i + 1 < pages; at += 4096) {
					if (((pa[i] + 4096) >> 36) != 0) {
						break;          /* (the next page alone answers it: the check above) */
					}
					pa[i + 1] = pa[i] + 4096;
					i++;
				}
			}
		}
		/* Read-only: what the caller asked, or what an import could only pin for reading. Write-back and shareability are
		 * checked, not used: every page is the kit's normal non-cacheable PTE (NativeAdrenoUserClient.cpp:329-338). */
		ro = !(m->permissions & 2) || bo->read_only;
		{
			/*
			 * CHX (G2): write-back inner-shareable PTEs for an IO-coherent owned BO, and (iceagx_rosnoop=1, the probe passed)
			 * for an import the GPU only reads whose every page is ordinary write-back RAM (pmap_cache_attributes: the
			 * default; a write-combined or device page keeps the non-cacheable PTE), caihong padGpuSnoopsReadImport's rule
			 */
			bool cached = false;

			if (r == kIOReturnSuccess && gpu_ == &agx_a840) {
				if (!bo->imported) {
					cached = bo->cc;
				} else if (!ro && (agx_cc_now() & 4) != 0) {
					/*
					 * KIT3 G3 (iceagx_rwsnoop=1, the probe passed): a GPU-writable import of write-back RAM, the same page rule
					 * (yzddmr6 8e45c11 piano-gpu-cohtest level 2; sheng 9a69dc2d GpuPowerProbe.cpp:1154)
					 */
					static volatile UInt32 agx_rw_counts[2];        /* writable imports snooped, their pages */

					cached = true;
					for (uint32_t i = 0; i < pages && cached; i++) {
						cached = (pmap_cache_attributes((ppnum_t)atop_64(pa[i])) & VM_WIMG_MASK) == VM_WIMG_DEFAULT;
					}
					if (cached) {
						UInt32 n = (UInt32)OSIncrementAtomic((volatile SInt32 *)&agx_rw_counts[0]);

						OSAddAtomic((SInt32)pages, (volatile SInt32 *)&agx_rw_counts[1]);
						if (n < 4 || (n & (n - 1)) == 0) {
							IOLog("agx: %s: writable import %u (%u pages) snooped: write-back inner-shareable PTEs; %u pages "
							    "so far (iceagx_rwsnoop=1)\n", name_, (unsigned)n + 1, pages, (unsigned)agx_rw_counts[1]);
						}
					}
				} else if (ro && (agx_cc_now() & 2) != 0) {
					cached = true;
					for (uint32_t i = 0; i < pages && cached; i++) {
						cached = (pmap_cache_attributes((ppnum_t)atop_64(pa[i])) & VM_WIMG_MASK) == VM_WIMG_DEFAULT;
					}
					if (cached) {
						UInt32 n = (UInt32)OSIncrementAtomic((volatile SInt32 *)&agx_cc_counts[1]);

						OSAddAtomic((SInt32)pages, (volatile SInt32 *)&agx_cc_counts[2]);
						if (n < 4 || (n & (n - 1)) == 0) {
							IOLog("agx: %s: read-only import %u (%u pages) snooped: write-back inner-shareable PTEs; %u pages "
							    "so far (iceagx_rosnoop=1)\n", name_, (unsigned)n + 1, pages, (unsigned)agx_cc_counts[2]);
						}
					}
				}
			}
			if (r == kIOReturnSuccess && (cached ? hakios_iceland_gpu_agx_map_cc(space_, m->iova, pa, pages, ro, true) :
			    gpu_->map(space_, m->iova, pa, pages, ro)) != 0) {
				r = gpu_->up() ? kIOReturnNoResources : kIOReturnNotReady;
			}
		}
		IODeleteData(pa, uint64_t, pages);
		if (r == kIOReturnSuccess) {
			bo->iova = m->iova;
			((AGXAbiU64 *)out)->value = m->iova;
		}
		break;
	}
	case mBoFree: {
		if ((bo = find(((const AGXAbiHandle *)in)->handle)) == NULL) {
			r = kIOReturnBadArgument;
		} else if (bo->leases != 0) {
			r = kIOReturnBusy;              /* (a CPU view still leased: NativeAdrenoUserClient.cpp:359) */
		} else if (bo->iova != 0 && bo->fence != 0 && !gpu_->done(bo->fence)) {
			r = kIOReturnBusy;              /* (later: the GPU may still read it; piano gpu-userspace.md:185) */
		} else {
			if (bo->iova != 0 && !stopped_ && gpu_->unmap(space_, bo->iova, bo->bytes) != 0) {
				if (gpu_->up() && hakios_iceland_gpu_tlbkeep()) {
					/*
					 * PUD-G2 (pudding fc83e188), icegpu_tlbkeep=1: its PTEs are gone but the TLB did not say it had
					 * forgotten them; a second free would find no PTE, sync nothing and give the pages back. So the
					 * buffer leaves the table now and its pages stay the GPU's (leaked on purpose, wired).
					 */
					IOLog("agx: %s: BoFree %llu (%llu bytes at %#llx): the TLB sync did not finish: its pages are kept "
					    "(icegpu_tlbkeep)\n", name_, bo->handle, bo->bytes, bo->iova);
					bzero(bo, sizeof(*bo));
					count_--;
					break;
				}
				r = gpu_->up() ? kIOReturnIOError : kIOReturnNotReady;
				break;
			}
			freed = bo->memory;
			freedView = bo->view;
			freedBytes = bo->bytes;
			freedOwned = !bo->imported;
			bzero(bo, sizeof(*bo));
			count_--;
		}
		break;
	}
	case mBoCpuMap: {
		if ((bo = find(((const AGXAbiHandle *)in)->handle)) == NULL) {
			r = kIOReturnBadArgument;
		} else if (bo->imported) {
			r = kIOReturnUnsupported;       /* (an import is the caller's own mapping: NativeAdrenoUserClient.cpp:700-701) */
		} else if (bo->leases == 0xffffffffu) {
			r = kIOReturnNoResources;
		} else {
			if (bo->view == NULL && agx_wc_explicit()) {
				bo->view = AGXBoView::make(bo->memory, round_page_64(bo->bytes), bo->cc);
			} else if (bo->view == NULL) {
				bo->memory->retain();   /* iceagx_wc=0: g6b-1's view, the buffer's own descriptor (a reference of its own) */
				bo->view = bo->memory;
			}
			if (bo->view == NULL) {
				r = kIOReturnNoMemory;
			} else {
				AGXAbiCpuMapReply reply = { (uint32_t)(bo - bos_) + 1, 0, bo->bytes };

				agx_bo_view_event(bo);          /* render1 */
				bo->leases++;
				memcpy(out, &reply, sizeof(reply));
			}
		}
		break;
	}
	case mBoCpuUnmap: {
		const AGXAbiCpuUnmap * u = (const AGXAbiCpuUnmap *)in;

		if (u->reserved != 0 || (bo = find(u->handle)) == NULL || u->token != (uint32_t)(bo - bos_) + 1) {
			r = kIOReturnBadArgument;
		} else if (bo->leases == 0) {
			r = kIOReturnBusy;
		} else if (--bo->leases == 0 && bo->view != NULL) {
			drop = bo->view;                /* the last lease takes the views down (NativeAdrenoPublish.cpp:966-977) */
			drop->retain();
			agx_bo_view_event(bo);          /* render1: the reap that follows resets the pages */
		}
		break;
	}
	case mSubmit: {
		const AGXAbiSubmit * s = (const AGXAbiSubmit *)in;
		uint32_t fence = 0;
		int k;

		if (s->buffer_count == 0 || s->buffer_count > kAGXMaxBuffers || s->reserved != 0 || s->queue >= kAGXQueues ||
		    !(queues_ & (1u << s->queue))) {
			r = kIOReturnBadArgument;
			break;
		}
		if (s->wait_fence != 0) {
			uint32_t wf = (uint32_t)s->wait_fence;

			if (s->wait_fence > 0xffffffffull || last_ == 0 || (int32_t)(wf - last_) > 0) {
				r = kIOReturnBadArgument;
				break;
			}
			if (!gpu_->done(wf)) {
				uint32_t ms = s->wait_timeout_ns == 0 ? 0 : s->wait_timeout_ns >= 0xffffffffull * 1000000 ? 0xffffffffu :
				    (uint32_t)((s->wait_timeout_ns + 999999) / 1000000);

				IOLockUnlock(lock_);
				{
					const uint64_t began = mach_absolute_time();

					k = gpu_->wait(wf, ms);
					noteWait(mach_absolute_time() - began);         /* render1 */
				}
				IOLockLock(lock_);
				if (closed_ || stopped_) {
					r = kIOReturnNotReady;
					break;
				}
				if (k != 0) {
					r = gpu_->up() ? kIOReturnTimeout : kIOReturnNotReady;
					break;
				}
			}
		}
		for (uint32_t i = 0; i < s->buffer_count && r == kIOReturnSuccess; i++) {
			const AGXAbiSubmitBuffer * b = &s->buffers[i];

			bo = find(b->handle);
			if (bo == NULL || bo->iova == 0 || b->bytes == 0 || (b->bytes & 3) || b->bytes / 4 > 0xfffff ||
			    b->iova < bo->iova || b->iova + b->bytes < b->iova || b->iova + b->bytes > bo->iova + bo->bytes) {
				r = kIOReturnBadArgument;
			} else {
				ib_[i] = b->iova;
				dw_[i] = (uint32_t)(b->bytes / 4);
			}
		}
		if (r != kIOReturnSuccess) {
			break;
		}
		{
			/* every owned buffer in the space write-combined again where a view took the attribute away (c0e3199
			 * NativeAdrenoSubmit.cpp:127-131 over NativeAdrenoVm.cpp:374-381) */
			static volatile SInt32 told;
			uint32_t reset = 0, bos = 0, views = 0, unviewed = 0;
			unsigned int had = 0;
			uint64_t began = mach_absolute_time(), pages = 0;
			/*
			 * render1, iceagx_wcscan=1 (default 0: every owned buffer, as above): only the buffers with a CPU view are
			 * walked. Only a view's pager sets a page's attribute (AGXBo's comment; bo->view stays set from the first
			 * BoCpuMap to the free), and every "write-combined again" line of the gains runs counted the BOs found back
			 * as all with a CPU view; the walk costs one pmap call a page of EVERY owned buffer each submission (gains2 g3:
			 * WindowServer 11977507 us over 2619 submissions, ~4.6 ms each, under lock_). Every 64th submission (and the
			 * first) still walks them all, as an audit: a page found back in a buffer WITHOUT a view is put right and
			 * counted ("audit" lines, first 8; the icerender rows' "missed"), so the switch shows its own safety.
			 */
			/*
			 * render1, iceagx_wcscan=2: per-buffer state (the r1 tablet run: every WindowServer buffer has a view, so
			 * mode 1 still walked 71297 pages, ~5.4 ms, a submission). A buffer is walked only while it is not known
			 * clean (agx_bo_view_event above); a walk that finds nothing counts as quiet once 250 ms have passed since
			 * the event, and two quiet walks make it clean. The audit walks every owned buffer at every 64th
			 * submission and at least once a second; pages found back in a buffer held clean (or, in mode 1, without
			 * a view) are put right, counted as "missed" and said (first 8), and the buffer goes back to being walked.
			 */
			const uint64_t now0 = began;
			uint64_t quiet_abs = 0, second_abs = 0;
			nanoseconds_to_absolutetime(250000000ull, &quiet_abs);
			nanoseconds_to_absolutetime(1000000000ull, &second_abs);
			const bool audit = wcscan_ != 0 && ((submits_ & 63) == 0 || now0 - lastAudit_ >= second_abs);
			const bool filtered = wcscan_ != 0 && !audit;

			for (uint32_t i = 0; i < cap_ && agx_wc_explicit(); i++) {
				AGXBo * b = &bos_[i];

				if (b->handle != 0 && b->iova != 0 && !b->imported && !b->cc) {    /* (CHX: a coherent BO is never WC) */
					if (filtered && (wcscan_ == 1 ? b->view == NULL : b->wc_clean)) {
						continue;
					}
					const bool held_clean = wcscan_ == 1 ? b->view == NULL : b->wc_clean;
					uint64_t span = round_page_64(b->bytes);
					uint32_t n = agx_bo_attr(b->memory, span, VM_WIMG_WCOMB, true, &had);

					pages += span / PAGE_SIZE;
					reset += n;
					bos += n != 0;
					views += n != 0 && b->view != NULL;
					unviewed += held_clean ? n : 0;
					if (wcscan_ == 2) {
						if (n != 0) {
							agx_bo_view_event(b);
						} else if (!b->wc_clean && now0 - b->wc_event >= quiet_abs && ++b->wc_quiet >= 2) {
							b->wc_clean = true;
						}
					}
				}
			}
			if (audit) {
				lastAudit_ = now0;
			}
			{
				const uint64_t took = mach_absolute_time() - began;

				look_ += took;
				lookMax_ = took > lookMax_ ? took : lookMax_;
				pagesWin_ += pages;
			}
			if (audit) {
				audits_++;
				if (unviewed != 0) {
					missed_ += unviewed;
					if (missedSaid_++ < 8) {
						IOLog("agx: %s: iceagx_wcscan=%u audit %u: %u pages of BOs held %s were back at %#x (put right; "
						    "the filtered walk would not have seen them)\n", name_, wcscan_, audits_, unviewed,
						    wcscan_ == 1 ? "without a view" : "clean", had);
					}
				}
			}
			if (reset != 0 && OSIncrementAtomic(&told) < 8) {
				IOLog("agx: %s: %u pages of %u BOs (%u with a CPU view) were back at attribute %#x: write-combined again\n",
				    name_, reset, bos, views, had);
			}
		}
		k = gpu_->submit(space_, ib_, dw_, s->buffer_count, &fence);
		if (k != 0) {
			/* -2: the ring stays full, Turnip waits for its oldest fence and tries again (kmd patch :1578-1608) */
			r = k == -2 ? kIOReturnBusy : gpu_->up() ? kIOReturnIOError : kIOReturnNotReady;
			break;
		}
		last_ = fence;
		submits_++;
		ibs_ += s->buffer_count;
		qfence_[s->queue] = fence;
		for (uint32_t i = 0; i < s->buffer_count; i++) {
			if ((bo = find(s->buffers[i].handle)) != NULL) {
				bo->fence = fence;
			}
		}
		((AGXAbiU64 *)out)->value = fence;
		break;
	}
	default:
		r = kIOReturnUnsupported;
		break;
	}
	IOLockUnlock(lock_);
	if (drop != NULL) {
		dropViews(drop);
		drop->release();
	}
	if (freed != NULL) {
		(void)releaseBo(freed, freedView, freedBytes, freedOwned);
	}
	return r;
}

IOReturn
AGXDeviceUserClient::externalMethod(uint32_t selector, IOExternalMethodArguments * arguments, IOExternalMethodDispatch * dispatch,
    OSObject * target, void * reference)
{
#pragma unused(dispatch, target, reference)
	const uint32_t * header;
	uint32_t outSize;
	IOReturn r;

	if (arguments == NULL || arguments->structureInputDescriptor != NULL || arguments->structureOutputDescriptor != NULL) {
		return kIOReturnBadArgument;    /* (every v2 record is inline: the largest, Submit's, is 3104 bytes) */
	}
	outSize = arguments->structureOutputSize;
	header = (const uint32_t *)arguments->structureInput;
	if (header != NULL && arguments->structureInputSize >= 8 && header[0] == kAGXTunnelMagic) {
		if (header[1] == kAGXTunnelProbe) {
			return kIOReturnSuccess;
		}
		r = run(header[1], (const uint8_t *)arguments->structureInput + 8, arguments->structureInputSize - 8,
		    arguments->structureOutput, &outSize);
	} else {
		r = run(selector, arguments->structureInput, arguments->structureInputSize, arguments->structureOutput, &outSize);
	}
	if (r == kIOReturnSuccess) {
		arguments->structureOutputSize = outSize;
	}
	return r;
}

/*
 * Progress markers (g6b-2): an open of type 0x4147xxxx, xxxx nonzero, is not a connection but one step of a process's
 * progress, refused as Adreno740 refuses it (a8fa18f NativeAdrenoPublish.cpp:1103-1151), so that a process the sandbox
 * admits to no selector or mapping, or that crashes, still leaves a trace. Adreno740 keeps them in its board's memory; here
 * they become kernel log lines:
 *   xxxx < 0x7000, or 0x7100..0x7ffd    "agx: <process> mark 0x<xxxx>" (1: the process starts)
 *   0x7fff (0x7ffe), then 0x70cc ...     one text line of characters cc: "agx: <process> text (report): <line>"
 *   0xc000 + r, then 0x8000..0xbfff      row r, two 7-bit characters a marker: "agx: <process> row <r>: <line>"
 * A pending line is written out when another starts, at a numeric marker, or at 63 characters. At most 32 lines a second
 * (those over it counted, and the count written once the second is over); not counted among the 24 opens logged.
 * Text and report lines are a client's results, so they are always written (and counted in the second's lines): on
 * ladder-1 the probe daemon's 32 test markers filled the second, its Turnip phase ended inside it, and its "T s.. r.."
 * line and the count were both lost (no marker came after to write the count).
 */
static IOLock * agx_marks_lock;
static struct {
	char proc[20];
	char line[64];
	uint32_t length;
	int kind;                       /* 0 none, 1 text, 2 report, 3 row */
	uint32_t row;
	uint64_t window;                /* the second (mach_absolute_time) the counts below are for */
	uint32_t lines, dropped;
} agx_marks;

static void
agx_mark_say(bool result, const char * fmt, ...) __printflike(2, 3);

static void
agx_mark_say(bool result, const char * fmt, ...)
{
	uint64_t now = mach_absolute_time(), ns = 0;
	va_list ap;

	absolutetime_to_nanoseconds(now - agx_marks.window, &ns);
	if (agx_marks.window == 0 || ns >= 1000000000ull) {
		if (agx_marks.dropped != 0) {
			IOLog("agx: %u marker lines not logged (over 32 a second)\n", agx_marks.dropped);
		}
		agx_marks.window = now;
		agx_marks.lines = 0;
		agx_marks.dropped = 0;
	}
	if (agx_marks.lines >= 32 && !result) {
		agx_marks.dropped++;
		return;
	}
	agx_marks.lines++;
	va_start(ap, fmt);
	IOLogv(fmt, ap);
	va_end(ap);
}

static void
agx_mark_flush(void)
{
	if (agx_marks.length == 0) {
		/* (an empty line says nothing) */
	} else if (agx_marks.kind == 3) {
		agx_mark_say(false, "agx: %s row %u: %s\n", agx_marks.proc, agx_marks.row, agx_marks.line);
	} else if (agx_marks.kind != 0) {
		agx_mark_say(true, "agx: %s text%s: %s\n", agx_marks.proc, agx_marks.kind == 2 ? " (report)" : "", agx_marks.line);
	}
	agx_marks.kind = 0;
	agx_marks.length = 0;
	agx_marks.line[0] = 0;
}

static void
agx_mark_char(char c)
{
	agx_marks.line[agx_marks.length++] = c >= 0x20 && c < 0x7f ? c : '.';
	agx_marks.line[agx_marks.length] = 0;
	if (agx_marks.length >= sizeof(agx_marks.line) - 1) {
		int kind = agx_marks.kind;

		agx_mark_flush();
		agx_marks.kind = kind;          /* (the line goes on in the next) */
	}
}

static void
agx_mark(uint32_t value)
{
	char proc[20] = {};

	if (agx_marks_lock == NULL) {
		IOLock * lock = IOLockAlloc();

		if (!OSCompareAndSwapPtr(NULL, lock, (void * volatile *)&agx_marks_lock)) {
			IOLockFree(lock);
		}
	}
	if (agx_marks_lock == NULL) {
		return;
	}
	proc_selfname(proc, sizeof(proc));
	IOLockLock(agx_marks_lock);
	if (agx_marks.kind != 0 && strncmp(agx_marks.proc, proc, sizeof(proc)) != 0) {
		agx_mark_flush();               /* (another process's line ends here) */
	}
	if (value >= 0xc000) {
		agx_mark_flush();
		agx_marks.kind = 3;
		agx_marks.row = value & 0x3f;
	} else if (value >= 0x8000) {
		if (agx_marks.kind == 3) {
			for (uint32_t c = (value >> 7) & 0x7f, i = 0; i < 2; i++, c = value & 0x7f) {
				if (c != 0) {
					agx_mark_char((char)c);
				}
			}
		}
	} else if (value == 0x7fff || value == 0x7ffe) {
		agx_mark_flush();
		agx_marks.kind = value == 0x7fff ? 1 : 2;
	} else if (value >= 0x7000 && value < 0x7100) {
		if (agx_marks.kind == 1 || agx_marks.kind == 2) {
			agx_mark_char((char)(value & 0xff));
		}
	} else {
		agx_mark_flush();
		agx_mark_say(false, "agx: %s mark %#x%s\n", proc, value, value == 1 ? " (start)" : "");
	}
	if (agx_marks.kind != 0) {
		strlcpy(agx_marks.proc, proc, sizeof(agx_marks.proc));
	}
	IOLockUnlock(agx_marks_lock);
}

/*
 * w3-agxclients, boot-arg iceagx_clients=NAME[,NAME...] (absent: every process, as before): only the processes named (their
 * name as proc_selfname gives it, compared whole) get the device user client of type 0x4147; any other process is refused as
 * when the GPU spaces run out (kIOReturnBusy), so the plugin makes it no Metal device ("no-device ... VkResultCode(-3)") and it
 * draws on the CPU. The only tablet login whose Dock, menu bar and widgets drew (runs/w3-power-ds/20261115-170130, 8 spaces)
 * had 11 clients refused that way; with 32 spaces every client got a device and iconservicesagent aborted under Core Image.
 * macos-uke gives only WindowServer a device unless uke-metal-clients= names more (gpu/plugin/0001-macos-windowserver.patch).
 * The kernel's own clients (the self-tests) are never refused. Read once, at the first open.
 */
static bool
agx_client_listed(const char * name)
{
	static char list[256];
	static int state = -1;          /* -1: not read yet, 0: no list (everyone), 1: a list */

	if (state < 0) {
		state = PE_parse_boot_arg_str("iceagx_clients", list, sizeof(list)) && list[0] != '\0' ? 1 : 0;
	}
	if (state == 0) {
		return true;
	}
	size_t n = strnlen(name, 64);

	for (const char * at = list; n != 0 && *at != '\0';) {
		const char * end = at;

		while (*end != '\0' && *end != ',') {
			end++;
		}
		if ((size_t)(end - at) == n && strncmp(at, name, n) == 0) {
			return true;
		}
		at = *end == ',' ? end + 1 : end;
	}
	return false;
}

/* type 0x4147 with iceagx_client=1: the ABI v2 client (its GPU space when the GPU serves); every other open refused, named */
IOReturn
AGXAccelerator::newUserClient(task_t owningTask, void * securityID, UInt32 type, OSDictionary * properties,
    IOUserClient ** handler)
{
	uint32_t client = 0;
	AGXDeviceUserClient * uc = NULL;
	IOUserClient * made = NULL;
	IOReturn r = kIOReturnUnsupported;
	char name[20] = {};
	bool listed = true;

	if (handler != NULL) {
		*handler = NULL;
	}
	PE_parse_boot_argn("iceagx_client", &client, sizeof(client));
	if (client != 0 && (type >> 16) == kAGXOpenType && (type & 0xffff) != 0) {
		agx_mark(type & 0xffff);        /* a progress marker, refused (above agx_mark) */
		return kIOReturnUnsupported;
	}
	if (client != 0 && type == kAGXOpenType && handler != NULL && owningTask != kernel_task) {
		char who[33] = {};

		proc_selfname(who, sizeof(who));
		listed = agx_client_listed(who);
		if (!listed) {
			static volatile SInt32 agx_unlisted;
			SInt32 n = OSIncrementAtomic(&agx_unlisted);

			/* the first 32, then every 256th with the count */
			if (n < 32) {
				IOLog("agx: %s: not on iceagx_clients: no device\n", who);
			} else if ((n & 255) == 0) {
				IOLog("agx: %s: not on iceagx_clients: no device (%d refused so far)\n", who, (int)n + 1);
			}
			r = kIOReturnBusy;      /* (as no free GPU space: mount's answer) */
		}
	}
	if (client != 0 && type == kAGXOpenType && handler != NULL && listed) {
		uc = AGXDeviceUserClient::make(owningTask, securityID, type, properties);
		if (uc != NULL && uc->attach(this)) {
			if (uc->start(this) && (r = uc->mount()) == kIOReturnSuccess) {
				made = uc;
			} else {
				uc->detach(this);
			}
		}
		if (made == NULL) {
			OSSafeReleaseNULL(uc);
		}
	}
	if (OSIncrementAtomic(&agx_opens) < 24) {
		proc_selfname(name, sizeof(name));
		IOLog("agx: %s opens type %#x: %s%s\n", name, (unsigned)type, made == NULL ? (!listed ? "refused (not on iceagx_clients)" : r == kIOReturnBusy ? "refused (no GPU space)" :
		    "refused") : uc->isLive() ? "ABI v2 client" : "ABI v2 client (skeleton)",
		    agx_is_render_server(name, sizeof(name)) ? " [render server]" : "");
	}
	if (made == NULL) {
		return r == kIOReturnSuccess ? kIOReturnUnsupported : r;
	}
	*handler = made;
	return kIOReturnSuccess;
}

/* who looks for the plug-in: Metal's discovery reads MetalPluginName in every process that asks for a device */
static void
agx_note_read(const char * key)
{
	char name[20] = {};

	if (key == NULL || strcmp(key, "MetalPluginName") != 0 || OSIncrementAtomic(&agx_reads) >= 24) {
		return;
	}
	proc_selfname(name, sizeof(name));
	IOLog("agx: %s reads MetalPluginName%s\n", name, agx_is_render_server(name, sizeof(name)) ? " [render server]" : "");
}

OSObject *
AGXAccelerator::copyProperty(const OSSymbol * key) const
{
	agx_note_read(key != NULL ? key->getCStringNoCopy() : NULL);
	return IOService::copyProperty(key);
}

OSObject *
AGXAccelerator::copyProperty(const OSString * key) const
{
	agx_note_read(key != NULL ? key->getCStringNoCopy() : NULL);
	return IOService::copyProperty(key);
}

OSObject *
AGXAccelerator::copyProperty(const char * key) const
{
	agx_note_read(key);
	return IOService::copyProperty(key);
}

/* ---- publication ----------------------------------------------------------------------------------------------------- */

static IOLock * agx_lock;
static NativeAdrenoGpuPublished * agx_nub;
static bool agx_personality_added;

static IOLock *
agx_lock_get(void)
{
	if (agx_lock == NULL) {
		IOLock * lock = IOLockAlloc();

		if (!OSCompareAndSwapPtr(NULL, lock, (void * volatile *)&agx_lock)) {
			IOLockFree(lock);
		}
	}
	return agx_lock;
}

/* IOGraphicsFamily's IOAccelerator: its metaclass, by name; the kext is loaded first if nothing has loaded it yet */
static const OSMetaClass *
agx_base_find(void)
{
	const OSSymbol * name = OSSymbol::withCStringNoCopy(kAGXBaseName);
	const OSMetaClass * base = name != NULL ? OSMetaClass::getMetaClassWithName(name) : NULL;

	if (name != NULL && base == NULL) {
		OSReturn r = OSKextLoadKextWithIdentifier(kAGXBaseKext);

		base = OSMetaClass::getMetaClassWithName(name);
		IOLog("agx: %s loaded now (%#x): %s %s\n", kAGXBaseKext, r, kAGXBaseName, base != NULL ? "found" : "MISSING");
	}
	OSSafeReleaseNULL(name);
	return base;
}

/* the late class (agx_lock held) */
static bool
agx_class_register(void)
{
	const OSMetaClass * base;
	const OSSymbol * kext;
	AGXAccelerator::MetaClass * meta;
	void * handle;
	OSReturn r;

	if (AGXAccelerator::gMeta != NULL) {
		return true;
	}
	base = agx_base_find();
	if (base == NULL) {
		IOLog("agx: no %s class: no accelerator\n", kAGXBaseName);
		return false;
	}
	kext = base->getKmodName();
	/* the shape UniXNU audited in this collection (ioaccelerator-base-abi-26C5035r.json): IOService's, 136 bytes */
	if (base->getSuperClass() != IOService::metaClass || base->getClassSize() != sizeof(IOService) ||
	    sizeof(AGXAccelerator) != sizeof(IOService)) {
		IOLog("agx: %s (%s, %u B) is not IOService's direct subclass of %u B: refused\n", kAGXBaseName,
		    kext != NULL ? kext->getCStringNoCopy() : "?", base->getClassSize(), (unsigned)sizeof(IOService));
		return false;
	}
	handle = OSMetaClass::preModLoad(kOSKextKernelIdentifier);
	if (handle == NULL) {
		IOLog("agx: preModLoad failed\n");
		return false;
	}
	meta = ::new (agx_meta_storage) AGXAccelerator::MetaClass(base);     /* (the global placement form: OSMetaClass hides new) */
	r = OSMetaClass::postModLoad(handle);
	if (r != kOSReturnSuccess) {
		/* (the metaclass stays in its storage, unregistered and unused) */
		IOLog("agx: %s not registered (%#x)\n", kAGXClassName, r);
		return false;
	}
	AGXAccelerator::gMeta = meta;
	IOLog("agx: %s registered late: super %s (%s, %u B) < %s\n", kAGXClassName, kAGXBaseName,
	    kext != NULL ? kext->getCStringNoCopy() : "?", base->getClassSize(), base->getSuperClass()->getClassName());
	return true;
}

/* one string property of the personality (OSPtr is a plain retained pointer in this file) */
static bool
agx_set(OSDictionary * dictionary, const char * key, const char * value)
{
	const OSSymbol * v = OSSymbol::withCString(value);
	bool ok = v != NULL && dictionary->setObject(key, v);

	OSSafeReleaseNULL(v);
	return ok;
}

/* the personality, in IOKit's catalogue (agx_lock held): matched when the nub is registered */
static bool
agx_personality_add(void)
{
	OSDictionary * personality;
	OSArray * array = NULL;
	bool ok = false;

	if (agx_personality_added) {
		return true;
	}
	personality = OSDictionary::withCapacity(8);
	if (personality != NULL &&
	    agx_set(personality, kIOClassKey, kAGXClassName) &&
	    agx_set(personality, kIOProviderClassKey, kAGXNubName) &&
	    agx_set(personality, kIOMatchCategoryKey, kAGXMatchCategory) &&
	    agx_set(personality, kCFBundleIdentifierKey, kOSKextKernelIdentifier) &&
	    agx_set(personality, "MetalPluginName", kAGXPluginName) &&
	    agx_set(personality, "MetalPluginClassName", kAGXPluginClassName)) {
		const OSObject * objects[1] = { personality };
		uint32_t glbundle = 0;

		/*
		 * K2 D8 (wave 1129b), boot-arg agx-glbundle=1 (default 0: no key, today's personality): the accelerator names
		 * the desktop OpenGL renderer bundle, IOGLBundleName (idea: ios-hotdogg 0046 a8735cbc, MIT, where every GL
		 * context was nil without it; its value there, NativeAdrenoMetal, is the iOS one). The value is the only desktop
		 * GL renderer in the 26C5035r /System/Library/Extensions, AppleMetalOpenGLRenderer.bundle (local strings, GPU2
		 * lane). That renderer may need AGX-only SPI: owner-present runs only.
		 */
		if (PE_parse_boot_argn("agx-glbundle", &glbundle, sizeof(glbundle)) && glbundle == 1) {
			bool set = agx_set(personality, "IOGLBundleName", "AppleMetalOpenGLRenderer");

			IOLog("agx: agx-glbundle=1: IOGLBundleName AppleMetalOpenGLRenderer%s\n", set ? "" : " NOT SET");
		}

		array = OSArray::withObjects(objects, 1);
		ok = array != NULL && gIOCatalogue->addDrivers(array, false);
	}
	OSSafeReleaseNULL(array);
	OSSafeReleaseNULL(personality);
	agx_personality_added = ok;
	IOLog("agx: personality %s on %s (%s; %s / %s): %s\n", kAGXClassName, kAGXNubName, kAGXMatchCategory, kAGXPluginName,
	    kAGXPluginClassName, ok ? "added" : "NOT ADDED");
	return ok;
}

/*
 * g6b, iceagx_selftest=1 (with iceagx_client=1): a kernel client drives the skeleton's wire once, right after the publish, in
 * the order of Turnip's first calls (piano 613a209 gpu-userspace.md:129-131): open 0x4147, the tunnel's probe, Query directly
 * and through the tunnel, a record of the wrong size, a refused method, close. The QEMU proof of the wire with no Metal
 * client, and g6b-1's harness for the back ends. One line: "agx: selftest PASS ..." or "agx: selftest FAIL at <step> (<ret>)".
 */
static IOReturn
agx_selftest_call(IOUserClient * uc, uint32_t selector, const void * in, uint32_t inSize, void * out, uint32_t * outSize)
{
	IOExternalMethodArguments a;
	IOReturn r;

	bzero(&a, sizeof(a));
	a.version = kIOExternalMethodArgumentsCurrentVersion;
	a.selector = selector;
	a.structureInput = in;
	a.structureInputSize = inSize;
	a.structureOutput = out;
	a.structureOutputSize = *outSize;
	r = uc->externalMethod(selector, &a, NULL, NULL, NULL);
	*outSize = a.structureOutputSize;
	return r;
}

static void
agx_selftest(AGXAccelerator * agx)
{
	const char * step = "open";
	IOUserClient * uc = NULL;
	uint32_t tunnel[2] = { kAGXTunnelMagic, kAGXTunnelProbe };
	uint8_t zero[8] = {};
	uint64_t stamp = 0;
	AGXAbiParams q;
	uint32_t n = 0;
	IOReturn r;

	r = agx->newUserClient(kernel_task, NULL, kAGXOpenType, NULL, &uc);
	if (r != kIOReturnSuccess || uc == NULL) {
		goto fail;
	}
	step = "probe";
	r = agx_selftest_call(uc, 0, tunnel, sizeof(tunnel), NULL, &n);
	if (r != kIOReturnSuccess) {
		goto fail;
	}
	step = "Query";
	bzero(&q, sizeof(q));
	n = sizeof(q);
	r = agx_selftest_call(uc, 1, NULL, 0, &q, &n);
	if (r != kIOReturnSuccess || n != sizeof(q) || q.abi_version != kAGXAbiVersion) {
		goto fail;
	}
	step = "tunnel Query";
	tunnel[1] = 1;
	bzero(&q, sizeof(q));
	n = sizeof(q);
	r = agx_selftest_call(uc, 0, tunnel, sizeof(tunnel), &q, &n);
	if (r != kIOReturnSuccess || n != sizeof(q) || q.abi_version != kAGXAbiVersion) {
		goto fail;
	}
	step = "size check";            /* BoAlloc takes 16 bytes: 8 must be refused as a bad argument */
	n = sizeof(stamp);
	r = agx_selftest_call(uc, 2, zero, sizeof(zero), &stamp, &n);
	if (r != kIOReturnBadArgument) {
		goto fail;
	}
	step = "refusal";               /* GetTimestamp's record is right, the method is not in this slice */
	n = sizeof(stamp);
	r = agx_selftest_call(uc, 7, NULL, 0, &stamp, &n);
	if (r != kIOReturnUnsupported) {
		goto fail;
	}
	uc->clientClose();
	uc->release();
	IOLog("agx: selftest PASS: open %#x, probe, Query x2 (ABI %u, %u/%u bits), size check, refusal, close\n",
	    (unsigned)kAGXOpenType, q.abi_version, q.input_bits, q.output_bits);
	return;
fail:
	if (uc != NULL) {
		uc->clientClose();
		uc->release();
	}
	IOLog("agx: selftest FAIL at %s (%#x)\n", step, r);
}

/*
 * g6b-1, iceagx_selftest=2 (with iceagx_client=1): a kernel client drives every method of ABI v2 through the client's own
 * entry (externalMethod, through the 'NTNL' tunnel on selector 0 as Turnip and the plugin call it), in the order of the
 * plugin's userland test (AdrenoMetal c1351337 NativeAdrenoUserTest.h:117-180): open, Query, GetDeviceInfo, BoAlloc,
 * BoMap, BoCpuMap and IOConnectMapMemory64's own path (mapClientMemory64, write-combined), an IB of CP_MEM_WRITEs written
 * through the CPU view, Submit, WaitFence, the values read back; then an import, a second queue, the timestamp, metadata,
 * priority, notes, the refusals (bad handles, out of range, wrong sizes, busy, double free, double close), close, and
 * two connections at once. With the GPU up (the tablet: the probe's window, agx_probe_window) it runs on the A840; with
 * no GPU (QEMU, iceagx=1) the client is the skeleton and the test checks its clean refusals. iceagx_selftest=3: the live
 * test on the software stand-in (QEMU). One line: "agx: selftest PASS 2 ..." or "agx: selftest FAIL 2 at <step> (<ret>)".
 */
static uint8_t * agx_wire;              /* the tunnel's record: 8 bytes + the largest record (Submit's) */

static IOReturn
agx_call(IOUserClient * uc, uint32_t method, const void * in, uint32_t inSize, void * out, uint32_t outSize)
{
	uint32_t n = outSize, header[2] = { kAGXTunnelMagic, method };

	if (inSize > sizeof(AGXAbiSubmit)) {
		return kIOReturnBadArgument;
	}
	memcpy(agx_wire, header, sizeof(header));
	if (inSize != 0) {
		memcpy(agx_wire + 8, in, inSize);
	}
	return agx_selftest_call(uc, 0, agx_wire, 8 + inSize, out, &n);
}

/* the open userland makes (IOServiceOpen -> newUserClient); with no accelerator (before the root), the same client unattached */
static IOReturn
agx_open(AGXAccelerator * agx, IOUserClient ** uc)
{
	AGXDeviceUserClient * d;
	IOReturn r;

	*uc = NULL;
	if (agx != NULL) {
		return agx->newUserClient(kernel_task, NULL, kAGXOpenType, NULL, uc);
	}
	d = AGXDeviceUserClient::make(kernel_task, NULL, kAGXOpenType, NULL);
	if (d == NULL) {
		return kIOReturnNoMemory;
	}
	if ((r = d->mount()) != kIOReturnSuccess) {
		d->release();
		return r;
	}
	*uc = d;
	return kIOReturnSuccess;
}

static void
agx_close(IOUserClient ** uc)
{
	if (*uc != NULL) {
		(void)(*uc)->clientClose();
		(*uc)->release();
		*uc = NULL;
	}
}

static uint32_t
agx_parity(uint32_t v)
{
	return 0x9669 >> (0xf & (v ^ v >> 4 ^ v >> 8 ^ v >> 12 ^ v >> 16 ^ v >> 20 ^ v >> 24 ^ v >> 28)) & 1;
}

/* PM4 CP_MEM_WRITE (type 7, opcode 0x3d): address, one value (the kit's api_selftest and the plugin's test write it so) */
static uint32_t *
agx_mem_write(uint32_t * w, uint64_t at, uint32_t value)
{
	w[0] = 7u << 28 | 3 | agx_parity(3) << 15 | 0x3du << 16 | agx_parity(0x3d) << 23;
	w[1] = (uint32_t)at;
	w[2] = (uint32_t)(at >> 32);
	w[3] = value;
	return w + 4;
}

#define AGX_EXPECT(what, call, want) do { step = (what); r = (call); if (r != (want)) { goto fail; } if ((want) != \
	        kIOReturnSuccess) { refused++; } } while (0)

static void
agx_selftest2(AGXAccelerator * agx, uint32_t mode)
{
	static const uint32_t V[6] = { 0x0adc0de1u, 0xfeed0002u, 0x600d0003u, 0x0b16b0b3u, 0x1a9071edu, 0x5ec0d005u };
	const char * step = "open";
	IOUserClient * uc = NULL, * b = NULL, * c = NULL;
	IOMemoryMap * view[3] = { NULL, NULL, NULL };
	volatile uint32_t * w[3] = { NULL, NULL, NULL };
	uint32_t * host = NULL, refused = 0, i, live, ok = 0;
	uint64_t at[3], t[2] = { 0, 0 }, st[2] = { 0, 0 }, ns = 0, began;
	AGXAbiParams q;
	AGXAbiDeviceInfo info;
	AGXAbiHandle h[3] = {}, imp = {}, h2 = {}, bh = {};
	AGXAbiCpuMapReply cr[3];
	AGXAbiU64 u = {}, f1 = {}, f2 = {}, queue = {};
	AGXAbiSubmit * s = NULL;
	AGXAbiMetadata meta;
	IOReturn r = kIOReturnSuccess;

	agx_wire = IONewData(uint8_t, 8 + sizeof(AGXAbiSubmit));
	s = IONewZero(AGXAbiSubmit, 1);
	if (agx_wire == NULL || s == NULL) {
		r = kIOReturnNoMemory;
		goto fail;
	}
	agx_soft_on = mode == 3;
	AGX_EXPECT("open", agx_open(agx, &uc), kIOReturnSuccess);
	step = "probe";
	{
		uint32_t probe[2] = { kAGXTunnelMagic, kAGXTunnelProbe }, n = 0;

		if ((r = agx_selftest_call(uc, 0, probe, sizeof(probe), NULL, &n)) != kIOReturnSuccess ||
		    (r = agx_selftest_call(uc, 255, probe, sizeof(probe), NULL, &n)) != kIOReturnSuccess) {
			goto fail;
		}
	}
	bzero(&q, sizeof(q));
	AGX_EXPECT("Query", agx_call(uc, mQuery, NULL, 0, &q, sizeof(q)), kIOReturnSuccess);
	step = "Query's answer";
	if (q.abi_version != kAGXAbiVersion) {
		goto fail;
	}
	live = q.flags & kAGXParamsHostImport;
	if (!live) {
		/* no GPU: the skeleton; every method but Query refused cleanly, nothing reaches hardware */
		if (mode != 2) {
			step = "the stand-in (not live)";
			goto fail;
		}
		for (i = 2; i <= kAGXMethods; i++) {
			bzero(s, sizeof(*s));
			bzero(&meta, sizeof(meta));
			AGX_EXPECT("refused method", agx_call(uc, i, s, agx_in[i], &meta, agx_out[i]), kIOReturnUnsupported);
		}
		AGX_EXPECT("size check", agx_call(uc, mBoAlloc, s, 8, h, 8), kIOReturnBadArgument);
		AGX_EXPECT("unknown method", agx_call(uc, kAGXMethods + 1, NULL, 0, NULL, 0), kIOReturnBadArgument);
		AGX_EXPECT("close", uc->clientClose(), kIOReturnSuccess);
		AGX_EXPECT("call after close", agx_call(uc, mQuery, NULL, 0, &q, sizeof(q)), kIOReturnNotReady);
		AGX_EXPECT("double close", uc->clientClose(), kIOReturnNotOpen);
		uc->release();
		uc = NULL;
		AGX_EXPECT("reopen", agx_open(agx, &b), kIOReturnSuccess);
		agx_close(&b);
		IOLog("agx: selftest PASS 2 (no GPU: the skeleton): open %#x, probe, Query (ABI %u, no HostImport), %u refusals "
		    "(methods 2..18, size, unknown, after close, double close), close, reopen\n", (unsigned)kAGXOpenType,
		    q.abi_version, refused);
		goto out;
	}

	/* the plugin's order: Query, GetDeviceInfo, two BOs, their maps, CPU views (NativeAdrenoUserTest.h:124-143) */
	step = "Query's live answer";
	if (q.input_bits != 39 || q.output_bits != 36 || q.max_bo_bytes == 0) {
		goto fail;
	}
	AGX_EXPECT("Query (direct selector)", agx_selftest_call(uc, mQuery, NULL, 0, &q, &(i = sizeof(q))), kIOReturnSuccess);
	bzero(&info, sizeof(info));
	AGX_EXPECT("GetDeviceInfo", agx_call(uc, mGetDeviceInfo, NULL, 0, &info, sizeof(info)), kIOReturnSuccess);
	step = "GetDeviceInfo's answer";
	if (info.chip_id == 0 || info.va_size == 0 || !(info.flags & kAGXDeviceClientIova) || info.gmem_bytes != 18u << 20) {
		goto fail;
	}
	at[0] = info.va_start;                  /* the IB */
	at[1] = info.va_start + 0x10000;        /* the target */
	at[2] = info.va_start + 0x100000;       /* 64 KiB, several pages */
	for (i = 0; i < 3; i++) {
		AGXAbiBoAlloc a = { i == 2 ? 0x10000ull : 4096ull, 12, 0 };
		AGXAbiBoMap m = { 0, at[i], i == 0 ? 1u : 3u, 0, 2, 0 };

		AGX_EXPECT("BoAlloc", agx_call(uc, mBoAlloc, &a, sizeof(a), &h[i], sizeof(h[i])), kIOReturnSuccess);
		m.handle = h[i].handle;
		AGX_EXPECT("BoMap", agx_call(uc, mBoMap, &m, sizeof(m), &u, sizeof(u)), kIOReturnSuccess);
		AGX_EXPECT("BoCpuMap", agx_call(uc, mBoCpuMap, &h[i], sizeof(h[i]), &cr[i], sizeof(cr[i])), kIOReturnSuccess);
		/* IOConnectMapMemory64's path (is_io_connect_map_memory_into_task -> mapClientMemory64), in the mode Turnip asks:
		 * cached with Query flag 2, else write-combined (turnip-darwin-kmd.patch :1246-1248); either way write-combined */
		step = "the CPU view";
		view[i] = uc->mapClientMemory64(cr[i].token, kernel_task, kIOMapAnywhere |
		    ((q.flags & kAGXParamsOwnedCoherent) ? kIOMapCopybackCache : kIOMapWriteCombineCache));
		if (view[i] != NULL && (view[i]->getMapOptions() & kIOMapCacheMask) != kIOMapWriteCombineCache) {
			step = "the CPU view (not write-combined)";
			r = kIOReturnVMError;
			goto fail;
		}
		if (view[i] == NULL || view[i]->getLength() < cr[i].bytes || cr[i].bytes != a.bytes) {
			r = kIOReturnVMError;
			goto fail;
		}
		w[i] = (volatile uint32_t *)view[i]->getVirtualAddress();
		{
			/* (what mapping the view did to the page's attribute: BoAlloc left it write-combined; a submission re-asserts) */
			IOByteCount len = 0;
			ppnum_t pn = (ppnum_t)atop_64(view[i]->getPhysicalSegment(0, &len, kIOMemoryMapperNone));

			w[i][0] = 0;
			IOLog("agx: selftest: BO %u's first page with its CPU view mapped and written: attribute %#x (write-combined %#x)\n",
			    i, pn != 0 ? pmap_cache_attributes(pn) : ~0u, (unsigned)VM_WIMG_WCOMB);
		}
	}
	/* an import: kernel pages of this (kernel) client's own, 4 KiB-aligned, written and pushed out first */
	step = "import's pages";
	host = (uint32_t *)IOMallocAligned(PAGE_SIZE, PAGE_SIZE);
	if (host == NULL) {
		r = kIOReturnNoMemory;
		goto fail;
	}
	for (i = 0; i < 1024; i++) {
		host[i] = 0x5a5a0000u | i;
	}
	agx_push(host, 4096);
	{
		AGXAbiBoImport im = { (uint64_t)(uintptr_t)host, 4096 };
		AGXAbiBoMap m = { 0, info.va_start + 0x200000, 3, 0, 2, 0 };

		AGX_EXPECT("BoImport", agx_call(uc, mBoImport, &im, sizeof(im), &imp, sizeof(imp)), kIOReturnSuccess);
		m.handle = imp.handle;
		AGX_EXPECT("BoMap (import)", agx_call(uc, mBoMap, &m, sizeof(m), &u, sizeof(u)), kIOReturnSuccess);
		AGX_EXPECT("BoCpuMap (import)", agx_call(uc, mBoCpuMap, &imp, sizeof(imp), &meta, sizeof(cr[0])),
		    kIOReturnUnsupported);
	}
	/* the IB, written through its write-combined view (NativeAdrenoUserTest.h:145-157) */
	{
		uint32_t words[24], * p = words;

		for (i = 0; i < 1024; i++) {
			w[1][i] = 0xdeadbeef;
		}
		p = agx_mem_write(p, at[1] + 0, V[0]);
		p = agx_mem_write(p, at[1] + 4, V[1]);
		p = agx_mem_write(p, at[1] + 8, V[2]);
		p = agx_mem_write(p, at[2] + 0x4010, V[3]);             /* (the 64 KiB BO's second 16 KiB page) */
		p = agx_mem_write(p, info.va_start + 0x200000 + 4, V[4]);       /* (into the import) */
		for (i = 0; i < 20; i++) {
			w[0][i] = words[i];
		}
		p = agx_mem_write(words, at[1] + 16, V[5]);             /* the second submission's IB, at +0x100 */
		for (i = 0; i < 4; i++) {
			w[0][64 + i] = words[i];
		}
		__asm__ volatile ("dsb sy" ::: "memory");
	}
	bzero(s, sizeof(*s));
	s->buffer_count = 1;
	s->buffers[0] = { h[0].handle, at[0], 80 };
	began = mach_absolute_time();
	AGX_EXPECT("Submit", agx_call(uc, mSubmit, s, sizeof(*s), &f1, sizeof(f1)), kIOReturnSuccess);
	{
		AGXAbiWaitFence wf = { f1.value, 200000000ull };

		AGX_EXPECT("WaitFence", agx_call(uc, mWaitFence, &wf, sizeof(wf), NULL, 0), kIOReturnSuccess);
	}
	absolutetime_to_nanoseconds(mach_absolute_time() - began, &ns);
	__asm__ volatile ("dsb sy" ::: "memory");
	agx_push(host, 4096);                   /* (the import is cacheable for the CPU: its lines invalidated before the read) */
	ok = (w[1][0] == V[0]) + (w[1][1] == V[1]) + (w[1][2] == V[2]) + (w[1][3] == 0xdeadbeef) + (w[2][0x4010 / 4] == V[3]) +
	    (w[2][0] == 0) + (host[1] == V[4]) + (host[0] == 0x5a5a0000u);
	step = "the GPU's writes";
	if (ok != 8) {
		IOLog("agx: selftest read %#x %#x %#x %#x, %#x %#x, %#x %#x\n", w[1][0], w[1][1], w[1][2], w[1][3], w[2][0x4010 / 4],
		    w[2][0], host[1], host[0]);
		r = kIOReturnIOError;
		goto fail;
	}
	/* a second queue, its submission waiting on the first fence (Submit's wait_fence) */
	AGX_EXPECT("CreateQueue", agx_call(uc, mCreateQueue, &queue, sizeof(queue), &queue, sizeof(queue)), kIOReturnSuccess);
	s->queue = queue.value;
	s->wait_fence = f1.value;
	s->wait_timeout_ns = 100000000ull;
	s->buffers[0] = { h[0].handle, at[0] + 0x100, 16 };
	AGX_EXPECT("Submit (queue, wait)", agx_call(uc, mSubmit, s, sizeof(*s), &f2, sizeof(f2)), kIOReturnSuccess);
	{
		AGXAbiWaitFence wf = { f2.value, 100000000ull };

		AGX_EXPECT("WaitFence 2", agx_call(uc, mWaitFence, &wf, sizeof(wf), NULL, 0), kIOReturnSuccess);
	}
	step = "the second write";
	if ((int32_t)(uint32_t)(f2.value - f1.value) <= 0 || w[1][4] != V[5]) {
		r = kIOReturnIOError;
		goto fail;
	}
	AGX_EXPECT("CloseQueue", agx_call(uc, mCloseQueue, &queue, sizeof(queue), NULL, 0), kIOReturnSuccess);
	AGX_EXPECT("CloseQueue again", agx_call(uc, mCloseQueue, &queue, sizeof(queue), NULL, 0), kIOReturnBadArgument);
	AGX_EXPECT("GetTimestamp", agx_call(uc, mGetTimestamp, NULL, 0, &t[0], 8), kIOReturnSuccess);
	AGX_EXPECT("GetTimestamp 2", agx_call(uc, mGetTimestamp, NULL, 0, &t[1], 8), kIOReturnSuccess);
	step = "the timestamps";
	if (t[0] == 0 || t[1] < t[0]) {
		goto fail;
	}
	AGX_EXPECT("GetStatus (no counters)", agx_call(uc, mGetStatus, NULL, 0, st, sizeof(st)), kIOReturnUnsupported);
	bzero(&meta, sizeof(meta));
	meta.handle = h[1].handle;
	meta.bytes = 5;
	memcpy(meta.text, "g6b-1", 5);
	AGX_EXPECT("SetMetadata", agx_call(uc, mSetMetadata, &meta, sizeof(meta), NULL, 0), kIOReturnSuccess);
	meta.bytes = 64;
	bzero(meta.text, sizeof(meta.text));
	AGX_EXPECT("GetMetadata", agx_call(uc, mGetMetadata, &meta, sizeof(meta), &meta, sizeof(meta)), kIOReturnSuccess);
	step = "the metadata";
	if (meta.bytes != 5 || memcmp(meta.text, "g6b-1", 5) != 0) {
		goto fail;
	}
	{
		AGXAbiPriority p = { 0, 2 }, bad = { 3, 0 };
		AGXAbiNote note = { 1, 2, { 7, 9 } }, odd = { 9, 0, {} };

		AGX_EXPECT("SetPriority", agx_call(uc, mSetPriority, &p, sizeof(p), NULL, 0), kIOReturnSuccess);
		AGX_EXPECT("SetPriority 3", agx_call(uc, mSetPriority, &bad, sizeof(bad), NULL, 0), kIOReturnBadArgument);
		AGX_EXPECT("Note", agx_call(uc, mNote, &note, sizeof(note), NULL, 0), kIOReturnSuccess);
		AGX_EXPECT("Note kind", agx_call(uc, mNote, &odd, sizeof(odd), NULL, 0), kIOReturnBadArgument);
	}

	/* refusals: wrong sizes, bad handles, out of range, busy (NativeAdrenoUserClient.cpp's own checks) */
	{
		AGXAbiBoAlloc a = { 4097, 12, 0 }, z = { 0, 12, 0 };
		AGXAbiBoMap m = { 0xdead, info.va_start + 0x300000, 3, 0, 2, 0 };
		AGXAbiWaitFence wf = { 0, 0 };
		AGXAbiCpuUnmap cu = { h[1].handle, cr[1].token + 1, 0 };

		AGX_EXPECT("size check", agx_call(uc, mBoAlloc, &a, 8, &h2, sizeof(h2)), kIOReturnBadArgument);
		AGX_EXPECT("size check out", agx_call(uc, mQuery, NULL, 0, &q, 16), kIOReturnBadArgument);
		AGX_EXPECT("BoAlloc 4097", agx_call(uc, mBoAlloc, &a, sizeof(a), &h2, sizeof(h2)), kIOReturnBadArgument);
		AGX_EXPECT("BoAlloc 0", agx_call(uc, mBoAlloc, &z, sizeof(z), &h2, sizeof(h2)), kIOReturnBadArgument);
		AGX_EXPECT("BoMap bad handle", agx_call(uc, mBoMap, &m, sizeof(m), &u, sizeof(u)), kIOReturnBadArgument);
		m.handle = h[1].handle;
		AGX_EXPECT("BoMap twice", agx_call(uc, mBoMap, &m, sizeof(m), &u, sizeof(u)), kIOReturnBusy);
		a.bytes = 4096;
		AGX_EXPECT("BoAlloc 2", agx_call(uc, mBoAlloc, &a, sizeof(a), &h2, sizeof(h2)), kIOReturnSuccess);
		m.handle = h2.handle;
		m.iova = 0x1000;
		AGX_EXPECT("BoMap below the window", agx_call(uc, mBoMap, &m, sizeof(m), &u, sizeof(u)), kIOReturnBadArgument);
		m.iova = info.va_start + info.va_size;
		AGX_EXPECT("BoMap past the window", agx_call(uc, mBoMap, &m, sizeof(m), &u, sizeof(u)), kIOReturnBadArgument);
		m.iova = at[2] + 0x8000;
		AGX_EXPECT("BoMap overlapping", agx_call(uc, mBoMap, &m, sizeof(m), &u, sizeof(u)), kIOReturnBadArgument);
		m.iova = at[1] + 0x1000;
		m.reserved = 1;
		AGX_EXPECT("BoMap reserved", agx_call(uc, mBoMap, &m, sizeof(m), &u, sizeof(u)), kIOReturnBadArgument);
		AGX_EXPECT("BoFree 2", agx_call(uc, mBoFree, &h2, sizeof(h2), NULL, 0), kIOReturnSuccess);
		s->queue = 0;
		s->wait_fence = 0;
		s->buffer_count = 0;
		AGX_EXPECT("Submit none", agx_call(uc, mSubmit, s, sizeof(*s), &u, sizeof(u)), kIOReturnBadArgument);
		s->buffer_count = 1;
		s->buffers[0] = { h2.handle, at[0], 16 };
		AGX_EXPECT("Submit freed handle", agx_call(uc, mSubmit, s, sizeof(*s), &u, sizeof(u)), kIOReturnBadArgument);
		s->buffers[0] = { h[0].handle, at[0] + 4092, 8 };
		AGX_EXPECT("Submit past its BO", agx_call(uc, mSubmit, s, sizeof(*s), &u, sizeof(u)), kIOReturnBadArgument);
		s->buffers[0] = { h[0].handle, at[0], 16 };
		s->queue = 7;
		AGX_EXPECT("Submit closed queue", agx_call(uc, mSubmit, s, sizeof(*s), &u, sizeof(u)), kIOReturnBadArgument);
		AGX_EXPECT("WaitFence 0", agx_call(uc, mWaitFence, &wf, sizeof(wf), NULL, 0), kIOReturnBadArgument);
		wf.fence = f2.value + 1000;
		AGX_EXPECT("WaitFence ahead", agx_call(uc, mWaitFence, &wf, sizeof(wf), NULL, 0), kIOReturnBadArgument);
		AGX_EXPECT("BoCpuUnmap wrong token", agx_call(uc, mBoCpuUnmap, &cu, sizeof(cu), NULL, 0), kIOReturnBadArgument);
		AGX_EXPECT("BoFree leased", agx_call(uc, mBoFree, &h[1], sizeof(h[1]), NULL, 0), kIOReturnBusy);
		AGX_EXPECT("unknown method", agx_call(uc, kAGXMethods + 1, NULL, 0, NULL, 0), kIOReturnUnsupported);
		AGX_EXPECT("unknown selector", agx_selftest_call(uc, 40, NULL, 0, NULL, &(i = 0)), kIOReturnUnsupported);
	}

	/* the way back: views unmapped (IOConnectUnmapMemory64), leases given back, every BO freed, then once more */
	for (i = 0; i < 3; i++) {
		AGXAbiCpuUnmap cu = { h[i].handle, cr[i].token, 0 };
		IOByteCount len = 0;
		ppnum_t pn = (ppnum_t)atop_64(view[i]->getPhysicalSegment(0, &len, kIOMemoryMapperNone));

		/* an owned BO's page write-combined while it lives, the default attribute again once freed (AGXBo) */
		AGX_EXPECT("BO page write-combined", pn != 0 && (pmap_cache_attributes(pn) & VM_WIMG_MASK) == VM_WIMG_WCOMB ?
		    kIOReturnSuccess : kIOReturnInternalError, kIOReturnSuccess);
		view[i]->release();
		view[i] = NULL;
		w[i] = NULL;
		AGX_EXPECT("BoCpuUnmap", agx_call(uc, mBoCpuUnmap, &cu, sizeof(cu), NULL, 0), kIOReturnSuccess);
		AGX_EXPECT("BoCpuUnmap again", agx_call(uc, mBoCpuUnmap, &cu, sizeof(cu), NULL, 0), kIOReturnBusy);
		AGX_EXPECT("BoFree", agx_call(uc, mBoFree, &h[i], sizeof(h[i]), NULL, 0), kIOReturnSuccess);
		if (agx_wc_explicit()) {
			AGX_EXPECT("BO page default again", (pmap_cache_attributes(pn) & VM_WIMG_MASK) != VM_WIMG_WCOMB ?
			    kIOReturnSuccess : kIOReturnInternalError, kIOReturnSuccess);
		} else {
			IOLog("agx: selftest (iceagx_wc=0): a freed BO page at attribute %#x\n", pmap_cache_attributes(pn));
		}
		AGX_EXPECT("BoFree again", agx_call(uc, mBoFree, &h[i], sizeof(h[i]), NULL, 0), kIOReturnBadArgument);
	}
	AGX_EXPECT("BoFree (import)", agx_call(uc, mBoFree, &imp, sizeof(imp), NULL, 0), kIOReturnSuccess);
	AGX_EXPECT("close", uc->clientClose(), kIOReturnSuccess);
	AGX_EXPECT("call after close", agx_call(uc, mQuery, NULL, 0, &q, sizeof(q)), kIOReturnNotReady);
	AGX_EXPECT("double close", uc->clientClose(), kIOReturnNotOpen);
	uc->release();
	uc = NULL;
	/* two connections at once (a Metal process opens twice: enumeration, then the device), one closed with a BO left live */
	AGX_EXPECT("open b", agx_open(agx, &b), kIOReturnSuccess);
	AGX_EXPECT("open c", agx_open(agx, &c), kIOReturnSuccess);
	{
		AGXAbiBoAlloc a = { 8192, 12, 0 };
		AGXAbiBoMap m = { 0, info.va_start, 3, 0, 2, 0 };

		AGX_EXPECT("b BoAlloc", agx_call(b, mBoAlloc, &a, sizeof(a), &bh, sizeof(bh)), kIOReturnSuccess);
		m.handle = bh.handle;
		AGX_EXPECT("b BoMap", agx_call(b, mBoMap, &m, sizeof(m), &u, sizeof(u)), kIOReturnSuccess);
		AGX_EXPECT("c BoMap (b's handle)", agx_call(c, mBoMap, &m, sizeof(m), &u, sizeof(u)), kIOReturnBadArgument);
		AGX_EXPECT("c Query", agx_call(c, mQuery, NULL, 0, &q, sizeof(q)), kIOReturnSuccess);
	}
	AGX_EXPECT("close b (a BO live)", b->clientClose(), kIOReturnSuccess);
	AGX_EXPECT("close c", c->clientClose(), kIOReturnSuccess);
	b->release();
	c->release();
	b = c = NULL;
	/* progress markers (agx_mark): refused, logged ("mark 0x1 (start)", "text: g6b", "mark 0x2"), never opens */
	if (agx != NULL) {
		static const uint32_t marks[6] = { 0x1, 0x7fff, 0x7067, 0x7036, 0x7062, 0x2 };
		IOUserClient * m = NULL;
		SInt32 opens = agx_opens;

		for (i = 0; i < 6; i++) {
			AGX_EXPECT("marker", agx->newUserClient(kernel_task, NULL, ((uint32_t)kAGXOpenType << 16) | marks[i], NULL, &m),
			    kIOReturnUnsupported);
		}
		AGX_EXPECT("markers are no opens", agx_opens == opens && m == NULL ? kIOReturnSuccess : kIOReturnInternalError,
		    kIOReturnSuccess);
	}
	IOLog("agx: selftest PASS %u (%s%s): open %#x, probe, Query (ABI %u, %u/%u bits, HostImport, max %llu MiB), DeviceInfo "
	    "(chip %#x, GMEM %u MiB at %#llx, va %#llx+%#llx), 3 BOs + 1 import (%s) mapped, BO pages write-combined (default "
	    "once freed), IB of 5 CP_MEM_WRITEs: fence %llu in %llu us, 8/8 words; queue %llu fence %llu, timestamps "
	    "%llu..%llu, metadata, priority, note; %u refusals; close, double close; 2 connections%s\n", mode,
	    mode == 3 ? "software stand-in" : "GPU", agx == NULL ? ", unpublished" : "", (unsigned)kAGXOpenType,
	    q.abi_version, q.input_bits, q.output_bits, q.max_bo_bytes >> 20, info.chip_id, info.gmem_bytes >> 20,
	    info.gmem_base, info.va_start, info.va_size, agx_imports[0] != 0 ? "persistent" : "plain", f1.value, ns / 1000,
	    queue.value, f2.value, t[0], t[1], refused, agx != NULL ? "; 6 progress markers" : "");
	goto out;
fail:
	IOLog("agx: selftest FAIL %u at %s (%#x)%s\n", mode, step, r, agx == NULL ? " (unpublished)" : "");
out:
	for (i = 0; i < 3; i++) {
		OSSafeReleaseNULL(view[i]);
	}
	agx_close(&uc);
	agx_close(&b);
	agx_close(&c);
	if (host != NULL) {
		IOFreeAligned(host, PAGE_SIZE);
	}
	if (s != NULL) {
		IODelete(s, AGXAbiSubmit, 1);
	}
	if (agx_wire != NULL) {
		IODeleteData(agx_wire, uint8_t, 8 + sizeof(AGXAbiSubmit));
		agx_wire = NULL;
	}
	agx_soft_on = false;
}

/* the GPU's way down (agx_accelerator_withdraw): every live connection gives its GPU space back while the API still serves */
static void
agx_clients_stop(const char * why)
{
	uint32_t n = 0;

	if (agx_clients_lock_get() == NULL) {
		return;
	}
	IOLockLock(agx_clients_lock);
	agx_stopping = true;
	for (AGXDeviceUserClient * c = agx_clients; c != NULL; c = c->next()) {
		c->stop();
		n++;
	}
	IOLockUnlock(agx_clients_lock);
	if (n != 0) {
		IOLog("agx: %u connection(s) gave the GPU back (%s)\n", n, why);
	}
}

/*
 * The GPU is up (or iceagx=1 says to act as if): the class, the personality, then the nub, registered synchronously, so the
 * accelerator is matched, started and registered when this returns. Thread context; it may load IOGraphicsFamily.
 */
bool
agx_accelerator_publish(const char * why)
{
	IOLock * lock = agx_lock_get();
	NativeAdrenoGpuPublished * nub = NULL;
	OSDictionary * matching;
	IOService * found;
	uint32_t selftest = 0;
	bool ok = false;

	if (lock == NULL) {
		return false;
	}
	IOLockLock(lock);
	if (agx_nub != NULL) {
		IOLockUnlock(lock);
		return true;
	}
	IOLog("agx: publish (%s)\n", why);
	if (agx_clients_lock_get() != NULL) {
		IOLockLock(agx_clients_lock);
		agx_stopping = false;           /* (connections may mount again) */
		IOLockUnlock(agx_clients_lock);
	}
	if (!agx_class_register() || !agx_personality_add()) {
		goto out;
	}
	nub = new NativeAdrenoGpuPublished;
	if (nub == NULL || !nub->init() || !nub->attach(IOService::getPlatform())) {
		IOLog("agx: no %s\n", kAGXNubName);
		OSSafeReleaseNULL(nub);
		goto out;
	}
	{
		/*
		 * kit2 g-gpu D3 (piano 42bc1518, facts only): the PCI-style identity browsers read from the accelerator's provider.
		 * Chrome's ANGLE (GetIORegistryDevices: IOServiceMatching("AGXAccelerator"), the entry and its parents) lists no GPU
		 * without "vendor-id"; Dawn's Metal adapter reads "vendor-id" / "device-id" from the accelerator's parent upward and
		 * otherwise falls back to the MTLDevice's name, which an Adreno's does not pass (no WebGPU adapter). As 4-byte
		 * little-endian OSData (the PCI layout): vendor 0x5143 (Qualcomm, as Turnip names it), device = the chip id
		 * (hakios_iceland_gpu.c chip_id, 0x44050a31 here; Dawn's mask 0xff000000: 0x44, Adreno 8xx), left out while it is 0
		 * (no GPU: iceagx=1). Set before registerService, so the accelerator never exists without them; no Apple identity.
		 * iceagx_pciid=0 leaves both out (default 1, as piano ships it).
		 */
		uint32_t pciid = 1, chip = 0;
		uint64_t gmem, trap, start, size;

		PE_parse_boot_argn("iceagx_pciid", &pciid, sizeof(pciid));
		if (pciid != 0) {
			const uint8_t vendor[4] = { 0x43, 0x51, 0, 0 };
			OSData * data = OSData::withBytes(vendor, sizeof(vendor));

			agx_a840.facts(&chip, &gmem, &trap, &start, &size);
			if (data != NULL) {
				nub->setProperty("vendor-id", data);
				data->release();
			}
			if (chip != 0) {
				const uint8_t device[4] = { (uint8_t)chip, (uint8_t)(chip >> 8), (uint8_t)(chip >> 16), (uint8_t)(chip >> 24) };

				data = OSData::withBytes(device, sizeof(device));
				if (data != NULL) {
					nub->setProperty("device-id", data);
					data->release();
				}
			}
			IOLog("agx: %s: vendor-id 0x5143, device-id %#x%s\n", kAGXNubName, chip, chip != 0 ? "" : " (none: no chip id)");
		}
	}
	nub->registerService(kIOServiceSynchronous);
	agx_nub = nub;
	ok = true;

	/* what Metal's discovery does: IOServiceMatching("IOAccelerator") */
	matching = IOService::serviceMatching(kAGXBaseName);
	found = matching != NULL ? IOService::waitForMatchingService(matching, 5 * NSEC_PER_SEC) : NULL;
	IOLog("agx: IOServiceMatching(\"%s\") finds %s%s\n", kAGXBaseName, found != NULL ? found->getMetaClass()->getClassName() :
	    "nothing in 5 s", found != NULL && found->getMetaClass() == AGXAccelerator::gMeta ? ": PUBLISHED" : "");
	if (found != NULL && found->getMetaClass() == AGXAccelerator::gMeta &&
	    PE_parse_boot_argn("iceagx_selftest", &selftest, sizeof(selftest)) && selftest != 0) {
		if (selftest == 1) {
			agx_selftest(static_cast<AGXAccelerator *>(found));
		} else if (selftest == 2 || selftest == 3) {
			agx_selftest2(static_cast<AGXAccelerator *>(found), selftest);
		}
		agx_selftest_done = true;
	}
	OSSafeReleaseNULL(found);
	OSSafeReleaseNULL(matching);
out:
	IOLockUnlock(lock);
	return ok;
}

/* the GPU's way down: every connection gives its GPU space back, then the nub is terminated, the accelerator with it */
void
agx_accelerator_withdraw(const char * why)
{
	IOLock * lock = agx_lock_get();
	NativeAdrenoGpuPublished * nub;

	if (lock == NULL) {
		return;
	}
	agx_clients_stop(why);
	IOLockLock(lock);
	nub = agx_nub;
	agx_nub = NULL;
	IOLockUnlock(lock);
	if (nub != NULL) {
		nub->terminate(kIOServiceSynchronous);
		nub->release();
		IOLog("agx: withdrawn (%s)\n", why);
	}
}

static void
agx_boot_thread(void * parameter, wait_result_t result)
{
#pragma unused(parameter, result)
	(void)agx_accelerator_publish("iceagx=1, no GPU");
}

/* from redwood_input_init (bsd_init, before launchd): boot-arg iceagx=1 */
void
agx_accelerator_boot(void)
{
	uint32_t on = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("iceagx", &on, sizeof(on)) || on == 0) {
		return;
	}
	if (kernel_thread_start(agx_boot_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}

/*
 * g6b-1 on the tablet (icegpu=6 icegpu_early=1: icegpu_run calls this once the stage-6 API self-test passed, the API still
 * serving, before its way down). With iceagx_client=1 iceagx_selftest=2 the accelerator is published (the GPU is up), the
 * client's self-test runs on the A840 inside that publish, and the accelerator is withdrawn before the kit goes down. If
 * IOAccelerator's class cannot be had before the root, the same client is tested unattached. Nothing otherwise.
 */
void
agx_probe_window(void)
{
	uint32_t client = 0, selftest = 0;

	if (!PE_parse_boot_argn("iceagx_client", &client, sizeof(client)) || client == 0 ||
	    !PE_parse_boot_argn("iceagx_selftest", &selftest, sizeof(selftest)) || selftest != 2) {
		return;
	}
	agx_selftest_done = false;
	(void)agx_accelerator_publish("icegpu=6: the probe's window, the ABI v2 client's self-test");
	if (!agx_selftest_done) {
		agx_selftest2(NULL, 2);
	}
	agx_accelerator_withdraw("the probe's way down");
}

#endif /* XNU_TARGET_OS_OSX */
