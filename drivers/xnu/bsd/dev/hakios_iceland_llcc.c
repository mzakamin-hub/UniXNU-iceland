/*
 * The OnePlus Pad 4's (iceland, SM8850 "kaanapali") LLCC slice ISLAND1 (SCID 12), the audio DSP's island cache: one read-only
 * look at it, for the DSP's fatal teardown (bsd/dev/hakios_iceland_adsp.c). No LLCC write here, by rule.
 *
 * Why the look. Tablet run final1 (runs/auto/results/final1/console.txt [1284.668]; the same line in dp4c, dp5, nxacall ...):
 * the DSP went fatal about 200 ms after a graph close with its last words "Island SCID 12 is not configured"; nobody
 * programs the LLCC under macOS. dsp1a (runs/auto/results/dsp1a/kmsg-all.txt [101.851]) read the broadcast-OR view fine
 * (ISLAND1's ATTR0..3 all 0) and took a synchronous external abort on the broadcast-AND view under Gunyah.
 *
 * K4 (C4, 05 Dec 2026): the programming (its boot-arg's 1..4: stores through the OR view, the bank views, the AND view's
 * probe, the shared words) is gone with its word, never on a line; the DSP is kept out of island mode by icekit3's holdclk instead
 * (hakios_iceland_adsp.c dsp_holdclk). What stays is the look: the OR view's ATTR0..3 and TRP_STATUS 12, one line, each
 * access one 32-bit load under ml_memory_probe's guard (osfmk/arm64/machine_routines.c). Not on QEMU (PSCI over hvc).
 *
 * Model: piano (lenzhang/UniXNU-xiaomipad8pro 5ba8df8, SM8750 macOS; package/PianoA830/board/PianoLlccAudit.h, SPDX
 * BSD-2-Clause-Patent, ported with attribution, the code our own): reads through the OR view alone. Sheng (UniXNU-sheng
 * main 9a69dc2): no LLCC code.
 * Kaanapali facts (linux a2e1ea44d3c3, GPL-2.0: facts only, nothing copied): kaanapali.dtsi:7976-7991 broadcast (OR) view
 * 0x34800000; llcc-qcom.c:4552-4570 TRP_ATTR0..3_CFG 0x41000 / 08 / 10 / 14 + 64 * slice; llcc-qcom.c:52, 22-25
 * TRP_STATUSn 4 + n * 0x1000, bit 0 ACTIVATE, bit 1 DEACTIVATE, bit 4 ACT_COMPLETE. So ATTR0..3 0x34841300..14 and
 * TRP_STATUS 12 0x3480c004.
 */
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <sys/systm.h>

extern uint32_t psci_smp_hvc;          /* osfmk/arm64/psci_smp.c: 1 = QEMU's virt, not the Pad */
extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern bool ml_memory_probe_read32(vm_offset_t va, uint32_t *value);

void hakios_iceland_llcc_island_look(const char *when);

#define L_OR            0x34800000UL            /* broadcast: a read is the OR of the banks */
#define L_SCID          12u
#define L_ATTR0         (0x41000u + 64u * L_SCID)       /* 0x41300 */
#define L_TRP_STATUS    (L_SCID * 0x1000u + 4u)         /* 0xc004 */

static const uint32_t l_attr_off[4] = { L_ATTR0, L_ATTR0 + 0x08u, L_ATTR0 + 0x10u, L_ATTR0 + 0x14u };

/* the two 4 KiB windows, each mapped on first use and kept for the boot (ml_io_unmap would not take one back as it is) */
enum { W_OR_ATTR, W_OR_TRP, W_COUNT };
static const uint64_t l_page[W_COUNT] = { L_OR + 0x41000u, L_OR + (L_TRP_STATUS & ~0xfffu) };
static vm_offset_t l_va[W_COUNT];

/* one register; false (and all ones) when it cannot be mapped or aborts, *bad its address */
static bool
l_rd(unsigned win, uint32_t off, uint32_t *v, uint64_t *bad)
{
	*v = 0xffffffffu;
	if (*bad != 0) {
		return false;
	}
	if (l_va[win] == 0) {
		l_va[win] = ml_io_map((vm_offset_t)l_page[win], 0x1000);
	}
	if (l_va[win] == 0 || !ml_memory_probe_read32(l_va[win] + (off & 0xfffu), v)) {
		*bad = l_page[win] + (off & 0xfffu);
		*v = 0xffffffffu;
		return false;
	}
	return true;
}

/* read only: ISLAND1's words through the OR view now (the DSP's fatal teardown) */
void
hakios_iceland_llcc_island_look(const char *when)
{
	uint32_t attr[4], trp;
	uint64_t bad = 0;
	bool ok = true;

	if (psci_smp_hvc) {
		return;
	}
	for (unsigned k = 0; k < 4; k++) {
		ok = l_rd(W_OR_ATTR, l_attr_off[k], &attr[k], &bad) && ok;
	}
	ok = l_rd(W_OR_TRP, L_TRP_STATUS, &trp, &bad) && ok;
	if (!ok) {
		printf("icellcc: %s: not readable (a synchronous abort or no mapping at %#llx)\n", when, (unsigned long long)bad);
		return;
	}
	printf("icellcc: %s: OR view ATTR0 %#x ATTR1 %#x ATTR2 %#x ATTR3 %#x, TRP_STATUS %#x\n", when, attr[0], attr[1], attr[2],
	    attr[3], trp);
}
