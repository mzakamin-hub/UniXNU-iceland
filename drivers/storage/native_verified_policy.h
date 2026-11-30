/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* The authenticated root policies that the source storage archive publishes to the kernel.
 *
 * One policy is the signed VerifiedRoot envelope (a 160-byte header, a 384-byte RSA-3072
 * signature and the 32-byte block hashes) for one root volume, together with its exact size. The
 * bytes live in read-only kernel memory for as long as the kernel runs; the block verifier reads
 * the hash table through this view and never from the loader's mapping.
 *
 * Shaped after UniXNU's drivers/VirtioMmioBlock/VerifiedBlockPolicy.h (4e1013e, BSD-2-Clause-Patent):
 * the same two fields in the same order, so a port of NativeVirtioBlock or ShengUfs can use this
 * array unchanged.
 */
#ifndef NATIVE_VERIFIED_POLICY_H
#define NATIVE_VERIFIED_POLICY_H
#include <stdint.h>

struct NativeVerifiedBlockPolicy {
	const uint8_t *manifest;
	uint64_t manifestBytes;
};

#if __cplusplus
static_assert(sizeof(struct NativeVerifiedBlockPolicy) == 16, "one policy view is two 8-byte fields");
#endif

/* Why the load stopped: vr_status (0..5, VerifiedRoot/include/verified_root.h) when an envelope was
 * refused, or one of these when it never got that far. */
#define NATIVE_ROOT_POLICY_NODE       100 /* no /chosen/memory-map in the device tree */
#define NATIVE_ROOT_POLICY_PROPERTY   101 /* no 16-byte RootPolicies property */
#define NATIVE_ROOT_POLICY_RANGE      102 /* address, size or the 256 MiB bound (D13) */
#define NATIVE_ROOT_POLICY_DESCRIPTOR 103 /* IOMemoryDescriptor::withPhysicalAddress failed */
#define NATIVE_ROOT_POLICY_MAPPING    104 /* the loader range could not be mapped */
#define NATIVE_ROOT_POLICY_COPY       105 /* kmem_alloc or the copy failed */
#define NATIVE_ROOT_POLICY_PROTECT    106 /* the copy could not be made read-only */
#define NATIVE_ROOT_POLICY_BUNDLE     107 /* VROOTB01 header, member table or count */

#ifdef __cplusplus
extern "C" {
#endif
extern struct NativeVerifiedBlockPolicy verified_root_policies[16];
extern uint64_t verified_root_policy_count;
/* The range the loader published in /chosen/memory-map/RootPolicies (deviation D12). */
extern uint64_t verified_root_policy_physical;
extern uint64_t verified_root_policy_bytes;
extern int native_source_root_policy_status;

/* vr_status name, or the NATIVE_ROOT_POLICY_* name. */
const char *native_source_root_policy_status_name(int status);
/* Map /chosen/memory-map/RootPolicies, copy it to read-only kernel memory, authenticate every
 * envelope against the compiled-in anchor and fill verified_root_policies[].
 * True when every policy authenticated; false leaves the array empty. */
bool native_source_root_policies_load(void);
/* The xnu hook (bsd_init.c, offline-owner-root-check=1): load once and log the outcome. */
void native_verified_root_probe(void);
#ifdef __cplusplus
}
#endif

#endif /* NATIVE_VERIFIED_POLICY_H */
