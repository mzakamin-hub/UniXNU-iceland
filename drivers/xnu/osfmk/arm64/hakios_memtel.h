/*
 * iceland macOS port, gains1 (21 Nov): the memory telemetry's snapshot record (osfmk/arm64/hakios_memtel.c, icemem=).
 * The kernel half is filled in osfmk/vm/vm_resident.c (iceland_memsnap_take), where the VM counters, the allocation
 * sites and the zones are in reach; the record lives on the telemetry thread's stack (no __DATA).
 */
#ifndef _ARM64_HAKIOS_MEMTEL_H_
#define _ARM64_HAKIOS_MEMTEL_H_

#include <stdint.h>

#define ICEMEM_TOP      5
#define ICEMEM_NAME     40

struct iceland_memsnap {
	/* pages */
	uint64_t wired, free, active, inactive, speculative;
	uint64_t cmp_resident;          /* pages holding compressed data (VM_PAGE_COMPRESSOR_COUNT) */
	uint64_t cmp_pages_in;          /* pages compressed into them (c_segment_pages_compressed) */
	/* bytes */
	uint64_t cmp_bytes;             /* compressor_bytes_used */
	uint64_t zones_wired, zones_alloc, kalloc_large;
	uint64_t zone_bytes[ICEMEM_TOP];
	char zone_name[ICEMEM_TOP][ICEMEM_NAME];
	uint64_t tag_bytes[ICEMEM_TOP];         /* the wired allocation sites' totals (VM_TAG_ACTIVE_UPDATE) */
	uint16_t tag[ICEMEM_TOP];
	char tag_name[ICEMEM_TOP][ICEMEM_NAME];
};

void iceland_memsnap_take(struct iceland_memsnap *m);

#endif /* _ARM64_HAKIOS_MEMTEL_H_ */
