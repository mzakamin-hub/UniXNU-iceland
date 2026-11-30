// SPDX-License-Identifier: BSD-2-Clause-Patent
/*
 * Authenticate the loader's root policy bundle in the kernel, before any storage driver exists.
 *
 * Port of UniXNU-sheng's package/SourceRootPolicies.cpp (UniXNU-sheng c7a0346, BSD-2-Clause-Patent)
 * with its IOKit handoff kept: /chosen/memory-map/RootPolicies carries {u64 physical, u64 size} and
 * the bytes are copied out of the loader's mapping before anything authenticates them. Ours differs
 * in three places, all named:
 *
 *   - the bound is 256 MiB, not 128 MiB (deviation D13): the full tables are 129.7 MiB for the OS
 *     and SystemOS images, and QEMU hands over the whole bundle. sheng's header-only policies stay
 *     under its bound; S8 returns to them.
 *   - the refusal is recorded (native_source_root_policy_status) and the probe logs it, so a
 *     negative control can name what refused the bundle instead of only that nothing loaded.
 *   - the probe (native_verified_root_probe) is here rather than in xnu: UniXNU's
 *     scripts/qemu-entry/verified-root-probe.c measures a linked-in manifest, and we have none
 *     (the envelope arrives at boot, deviation D12), so the probe logs what it authenticated.
 *
 * Nothing here changes root or AMFI policy: the array is published for the block devices of q24 and
 * later, and nothing consumes it yet.
 */
#include <IOKit/IODeviceTreeSupport.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IORegistryEntry.h>
#include <IOKit/IOService.h>
#include <libkern/c++/OSData.h>
#include <libkern/libkern.h>
#include <mach/mach_vm.h>
#include <vm/vm_kern.h>
#include <vm/vm_kern_xnu.h>
#include <vm/vm_map.h>
#include "verified_root.h"
#include "native_verified_policy.h"

extern "C" {
extern const uint8_t verified_root_key[];
extern const struct vr_crypto vr_xnu_crypto;

struct NativeVerifiedBlockPolicy verified_root_policies[16];
uint64_t verified_root_policy_count;
uint64_t verified_root_policy_physical;
uint64_t verified_root_policy_bytes;
int native_source_root_policy_status;
}

// The whole bundle in one mapping: 136,021,120 B for q23a's OS + SystemOS tables (deviation D13).
static const uint64_t kNativeRootPoliciesMaximum = 256ULL * 1024 * 1024;

static const char *
vr_status_name(int status)
{
	switch (status) {
	case VR_OK:
		return "VR_OK";
	case VR_FORMAT:
		return "VR_FORMAT";
	case VR_KEY:
		return "VR_KEY";
	case VR_SIGNATURE:
		return "VR_SIGNATURE";
	case VR_HASH_TABLE:
		return "VR_HASH_TABLE";
	case VR_BLOCK:
		return "VR_BLOCK";
	case NATIVE_ROOT_POLICY_NODE:
		return "no /chosen/memory-map";
	case NATIVE_ROOT_POLICY_PROPERTY:
		return "no RootPolicies property";
	case NATIVE_ROOT_POLICY_RANGE:
		return "range outside the bound";
	case NATIVE_ROOT_POLICY_DESCRIPTOR:
		return "no memory descriptor";
	case NATIVE_ROOT_POLICY_MAPPING:
		return "no mapping";
	case NATIVE_ROOT_POLICY_COPY:
		return "no read-only copy";
	case NATIVE_ROOT_POLICY_PROTECT:
		return "read-only copy not protected";
	case NATIVE_ROOT_POLICY_BUNDLE:
		return "not a VROOTB01 bundle";
	default:
		return "unknown";
	}
}

extern "C" const char *
native_source_root_policy_status_name(int status)
{
	return vr_status_name(status);
}

static uint64_t
read64(const uint8_t *p)
{
	uint64_t n = 0;
	for (unsigned i = 0; i != 8; ++i) {
		n |= uint64_t(p[i]) << (i * 8);
	}
	return n;
}

extern "C" bool
native_source_root_policies_load(void)
{
	if (verified_root_policy_count) {
		native_source_root_policy_status = VR_OK;
		return true;
	}
	IORegistryEntry *entry = IORegistryEntry::fromPath("/chosen/memory-map", gIODTPlane);
	if (!entry) {
		native_source_root_policy_status = NATIVE_ROOT_POLICY_NODE;
		return false;
	}
	// Read the property's bytes before the release: the entry owns the only reference to them.
	OSData *property = OSDynamicCast(OSData, entry->getProperty("RootPolicies"));
	uint64_t physical = 0, length = 0;
	if (property && property->getLength() == 16) {
		const auto *data = static_cast<const uint8_t *>(property->getBytesNoCopy());
		physical = read64(data);
		length = read64(data + 8);
	}
	entry->release();
	verified_root_policy_physical = physical;
	verified_root_policy_bytes = length;
	if (!physical || (physical & 4095) || length < 32 || length > kNativeRootPoliciesMaximum ||
	    physical > UINT64_MAX - length) {
		// The property's absence and a malformed range are the same refusal to a caller.
		native_source_root_policy_status = property ? NATIVE_ROOT_POLICY_RANGE : NATIVE_ROOT_POLICY_PROPERTY;
		return false;
	}
	IOMemoryDescriptor *descriptor = IOMemoryDescriptor::withPhysicalAddress(physical, length, kIODirectionIn);
	if (!descriptor) {
		native_source_root_policy_status = NATIVE_ROOT_POLICY_DESCRIPTOR;
		return false;
	}
	IOMemoryMap *mapping = descriptor->map();
	if (!mapping) {
		descriptor->release();
		native_source_root_policy_status = NATIVE_ROOT_POLICY_MAPPING;
		return false;
	}
	vm_offset_t allocation = 0;
	const vm_size_t allocationBytes = round_page(static_cast<vm_size_t>(length));
	const kern_return_t allocated = kmem_alloc(kernel_map, &allocation, allocationBytes,
	    static_cast<kma_flags_t>(KMA_KOBJECT | KMA_DATA), VM_KERN_MEMORY_SECURITY);
	if (allocated == KERN_SUCCESS) {
		memcpy(reinterpret_cast<void *>(allocation),
		    reinterpret_cast<const void *>(mapping->getVirtualAddress()), length);
	}
	mapping->release();
	descriptor->release();
	if (allocated != KERN_SUCCESS) {
		native_source_root_policy_status = NATIVE_ROOT_POLICY_COPY;
		return false;
	}
	// Protect the copy before authenticating it: later firmware or source mappings cannot alter the
	// bytes from which the policy pointers are published.
	if (mach_vm_protect(kernel_map, allocation, allocationBytes, TRUE, VM_PROT_READ) != KERN_SUCCESS) {
		native_source_root_policy_status = NATIVE_ROOT_POLICY_PROTECT;
		return false;
	}
	const auto *bytes = reinterpret_cast<const uint8_t *>(allocation);
	// "VROOTB01", u64 version, u64 count, u64 total, count * (u64 offset, u64 size), envelopes.
	if (memcmp(bytes, "VROOTB01", 8) || read64(bytes + 8) != 1 || read64(bytes + 24) != length) {
		native_source_root_policy_status = NATIVE_ROOT_POLICY_BUNDLE;
		return false;
	}
	const uint64_t count = read64(bytes + 16);
	if (!count || count > 16 || 32 + count * 16 > length) {
		native_source_root_policy_status = NATIVE_ROOT_POLICY_BUNDLE;
		return false;
	}
	uint64_t cursor = 32 + count * 16;
	for (uint64_t i = 0; i != count; ++i) {
		const uint64_t offset = read64(bytes + 32 + i * 16);
		const uint64_t size = read64(bytes + 40 + i * 16);
		if (offset != cursor || size < VR_HEADER_BYTES + VR_SIGNATURE_BYTES || size > length - cursor) {
			native_source_root_policy_status = NATIVE_ROOT_POLICY_BUNDLE;
			return false;
		}
		// A policy is either the whole envelope or only its signed header, whose hash table is a
		// userdata object that the storage driver reads and checks against the signed digest.
		struct vr_view view = {};
		const bool headerOnly = size == VR_HEADER_BYTES + VR_SIGNATURE_BYTES;
		const int opened = headerOnly ?
		    vr_open_header(bytes + offset, size, verified_root_key, 1, &vr_xnu_crypto, &view) :
		    vr_open(bytes + offset, size, verified_root_key, 1, &vr_xnu_crypto, &view);
		if (opened != VR_OK) {
			native_source_root_policy_status = opened;
			return false;
		}
		verified_root_policies[i] = {bytes + offset, size};
		cursor += size;
	}
	if (cursor != length) {
		native_source_root_policy_status = NATIVE_ROOT_POLICY_BUNDLE;
		return false;
	}
	verified_root_policy_count = count;
	native_source_root_policy_status = VR_OK;
	return true;
}

extern "C" void
native_verified_root_probe(void)
{
	// bsd_init.c calls this with offline-owner-root-check=1, before bsd_autoconf and before any
	// storage driver exists. One line either way: what authenticated, or what refused it.
	if (!native_source_root_policies_load()) {
		kprintf("owner root policies: refused (%s) from pa 0x%llx size %llu\n",
		    native_source_root_policy_status_name(native_source_root_policy_status),
		    (unsigned long long)verified_root_policy_physical,
		    (unsigned long long)verified_root_policy_bytes);
		return;
	}
	kprintf("owner root policies: %llu authenticated from pa 0x%llx size %llu (",
	    (unsigned long long)verified_root_policy_count,
	    (unsigned long long)verified_root_policy_physical,
	    (unsigned long long)verified_root_policy_bytes);
	for (uint64_t i = 0; i != verified_root_policy_count; ++i) {
		kprintf("%spolicy %llu: %llu B", i ? ", " : "", (unsigned long long)i,
		    (unsigned long long)verified_root_policies[i].manifestBytes);
	}
	kprintf(")\n");
}
