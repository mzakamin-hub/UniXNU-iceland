/*
 * USBH-B (27 Nov 2026): stream 0x40 (the USB controller) through an identity stage-1 context of the apps SMMU while Apple's
 * xHCI driver (iceusbh 0x80, hakios_iceland_usbh.h) has the controller. Included by hakios_iceland_usbcon.c (rd / wr / dsb /
 * USBH_SMMU_SAY) and by the host test (build/runs/usbh/tests/t-usbh-b.c, over a model of the SMMU).
 *
 * Why: Apple's USB code does no cache maintenance (Apple's fabric is coherent). The controller is dma-coherent (linux
 * a2e1ea44d3c3 kaanapali.dtsi:5060) but only when its transactions carry cacheable attributes, as Linux gives them
 * (IOMMU_CACHE mappings); with translation off they do not. So, as UniXNU-sheng QcomDwc3.cpp:345-418 smmuIdentity (BSD-2-
 * Clause-Patent, SM8550; piano SmmuIdentity.h is the same after it): a stage-1 context with an identity map of DRAM in 1 GiB
 * blocks, Normal write-back inner shareable, so IODMACommand's physical addresses come out as the same addresses, coherent.
 * No IOMapper. The blocks: 2 GiB .. 64 GiB (T0SZ 28, the walk starts at level 1); below 2 GiB there is no DRAM and a stray
 * access faults.
 *
 * The slot, OUR rule (the hardware differs from sheng's: sheng found the stream unmapped and refuses a mapped one):
 *   - on this SoC ABL already routes stream 0x40: data-a-live after `fastboot boot` (wsl/qcomusb/soc/Sm8850.h:14-16, 50-53;
 *     hakios_iceland_usbcon.c:36-41): stream 0x40 -> bank 3, translation off, stage 2 bypass (the device-mode console's DMA
 *     at physical addresses). Then (how 1) that bank itself gets the identity context if nothing else routes to it and its
 *     translation is off; the SMR and S2CR are not written at all (the fewest writes the hypervisor vets). Its CBAR is kept
 *     when it already is a stage-1 context (type 1), else written as the camera writes a free bank's (CBAR_OURS) and read back.
 *   - an SMR for the stream that bypasses (S2CR type 1): (how 3) its S2CR is pointed at a free bank (the camera's rule,
 *     hakios_iceland_camera_stream.h:694-790, sheng Sm8550AppsSmmu.c sm8550_apps_smmu_pick): bank >= 1, no valid SMR routes
 *     it, SCTLR.M 0, no fault bits, CBAR 0 or CBAR_OURS.
 *   - no SMR for the stream: (how 2) the first invalid SMR + a free bank; the SMR is read back (the hypervisor vets SMRs
 *     against the DT's iommus: u0er / unixnu-xiaomi17u 0501:5015, an unlisted SID reads back 0; 0x40 is listed).
 *   - an SMR that faults the stream (S2CR type 2), a bank in use (translation on, or another stream on it): REFUSED, nothing
 *     written, the host role is not entered.
 * ASID: the bank (Linux cfg->asid = cfg->cbndx; the ADSP's and the camera's rule) unless a live bank holds it, then the first
 * free 1..255. The way back (usbh_smmu_off, after the controller halted): translation off, the TLB flushed, the S2CR / SMR as
 * found; CBAR / CBA2R stay (the hypervisor refuses a stage-2 type back: the camera's note). Every access is one plain ldr / str
 * (the includer's rd / wr: Gunyah emulates GR0 and aborts an access without a syndrome, STATE 0z330).
 */
#ifndef HAKIOS_ICELAND_USBH_SMMU_H
#define HAKIOS_ICELAND_USBH_SMMU_H

#define USBH_SID                0x40u
#define USBH_CBAR_OURS          (1u << 16 | 3u << 8 | 0xfu << 12)     /* stage 1, stage 2 bypass: the camera's CBAR_OURS */
#define USBH_SMMU_BYTES         0x100000u

struct usbh_smmu {
	vm_offset_t g;                  /* the 1 MB window: GR0 at +0, GR1 at +page, bank b at +(numpage + b) * page */
	uint32_t nsmr, ncb, page, numpage;
	uint32_t smr, bank, asid, how;  /* how: 1 ABL's bank, 2 a new SMR + bank, 3 the stream's SMR to a new bank */
	uint32_t f_smr, f_s2cr, f_cbar, f_cba2r, f_sctlr;
	int on;
};

static inline vm_offset_t
usbh_cb(const struct usbh_smmu *s, uint32_t b)
{
	return s->g + (vm_offset_t)(s->numpage + b) * s->page;
}

static inline int
usbh_smr_matches(uint32_t smr)
{
	return (smr >> 31) && ((smr ^ USBH_SID) & 0x7fffu & ~((smr >> 16) & 0x7fffu)) == 0;
}

/* a valid SMR other than `self` routes (translates) to bank b */
static inline int
usbh_bank_routed(const struct usbh_smmu *s, uint32_t b, uint32_t self)
{
	for (uint32_t i = 0; i < s->nsmr && i < 128; i++) {
		uint32_t s2cr = rd(s->g + 0xc00 + 4 * i);

		if (i != self && (rd(s->g + 0x800 + 4 * i) >> 31) && ((s2cr >> 16) & 3) == 0 && (s2cr & 0xff) == b) {
			return 1;
		}
	}
	return 0;
}

static inline int
usbh_bank_free(const struct usbh_smmu *s, uint32_t b)
{
	uint32_t cbar;

	if (b == 0 || b >= s->ncb || (uint64_t)(s->numpage + b + 1) * s->page > USBH_SMMU_BYTES) {
		return 0;
	}
	cbar = rd(s->g + s->page + 4 * b);
	return !usbh_bank_routed(s, b, ~0u) && !(rd(usbh_cb(s, b)) & 1) && (cbar == 0 || cbar == USBH_CBAR_OURS) &&
	       !(rd(usbh_cb(s, b) + 0x58) & 0xc00001feu);
}

static inline int
usbh_asid_taken(const struct usbh_smmu *s, uint32_t self, uint32_t asid)
{
	for (uint32_t b = 0; b < s->ncb && (uint64_t)(s->numpage + b + 1) * s->page <= USBH_SMMU_BYTES; b++) {
		if (b != self && ((rd(usbh_cb(s, b)) & 1) || usbh_bank_routed(s, b, ~0u)) && (rd(usbh_cb(s, b) + 0x24) >> 16) == asid) {
			return 1;
		}
	}
	return 0;
}

/* reads only: which SMR, bank and ASID, and how; 0 a plan, < 0 refused (nothing written) */
static inline int
usbh_smmu_plan(struct usbh_smmu *s)
{
	uint32_t id0 = rd(s->g + 0x20), id1 = rd(s->g + 0x24), i, b, a, s2cr;

	s->nsmr = id0 & 0xff;
	s->ncb = id1 & 0xff;
	s->page = (id1 >> 31) ? 0x10000u : 0x1000u;
	s->numpage = 1u << (((id1 >> 28) & 7) + 1);
	if (id0 == 0xffffffffu || s->nsmr == 0 || s->ncb < 2) {
		return -1;
	}
	for (i = 0; i < s->nsmr && i < 128 && !usbh_smr_matches(rd(s->g + 0x800 + 4 * i)); i++) {
	}
	if (i < s->nsmr && i < 128) {
		s->smr = i;
		s2cr = rd(s->g + 0xc00 + 4 * i);
		switch ((s2cr >> 16) & 3) {
		case 0:                 /* translate: ABL's bank (bank 3 on data-a-live's reading) */
			b = s2cr & 0xff;
			if (b >= s->ncb || (uint64_t)(s->numpage + b + 1) * s->page > USBH_SMMU_BYTES) {
				return -2;
			}
			if (rd(usbh_cb(s, b)) & 1) {
				return -3;      /* translation on: someone's context, not ours to change */
			}
			if (usbh_bank_routed(s, b, i)) {
				return -4;      /* another stream on the same bank */
			}
			b = rd(s->g + s->page + 4 * b);
			if (b != 0 && ((b >> 16) & 3) != 1) {
				return -5;      /* a nested / stage-2 context */
			}
			s->bank = s2cr & 0xff;
			s->how = 1;
			break;
		case 1:                 /* bypass: point the S2CR at a free bank */
			for (b = 1; b < s->ncb && !usbh_bank_free(s, b); b++) {
			}
			if (b >= s->ncb) {
				return -6;
			}
			s->bank = b;
			s->how = 3;
			break;
		default:
			return -7;      /* the stream faults: not ours to open */
		}
	} else {
		for (i = 0; i < s->nsmr && i < 128 && (rd(s->g + 0x800 + 4 * i) >> 31); i++) {
		}
		if (i >= s->nsmr || i >= 128) {
			return -8;
		}
		for (b = 1; b < s->ncb && !usbh_bank_free(s, b); b++) {
		}
		if (b >= s->ncb) {
			return -6;
		}
		s->smr = i;
		s->bank = b;
		s->how = 2;
	}
	a = s->bank;
	if (a == 0 || a > 255 || usbh_asid_taken(s, s->bank, a)) {
		for (a = 1; a < 256 && usbh_asid_taken(s, s->bank, a); a++) {
		}
		if (a >= 256) {
			return -9;
		}
	}
	s->asid = a;
	s->f_smr = rd(s->g + 0x800 + 4 * s->smr);
	s->f_s2cr = rd(s->g + 0xc00 + 4 * s->smr);
	s->f_cbar = rd(s->g + s->page + 4 * s->bank);
	s->f_cba2r = rd(s->g + s->page + 0x800 + 4 * s->bank);
	s->f_sctlr = rd(usbh_cb(s, s->bank));
	return 0;
}

/* the identity table: one 4 KiB level-1 table, entries 2..63 = 1 GiB blocks (sheng's descriptor: AF, inner shareable,
 * AP read/write, attribute 0 = Normal write-back) */
static inline void
usbh_smmu_table(uint64_t *t)
{
	for (uint64_t i = 0; i < 512; i++) {
		t[i] = i >= 2 && i < 64 ? (i << 30 | 1ull << 10 | 3ull << 8 | 1ull << 6 | 1ull) : 0;
	}
}

static inline int
usbh_wait_clear(vm_offset_t a, uint32_t mask)
{
	for (uint32_t i = 0; i < 100000; i++) {
		if (!(rd(a) & mask)) {
			return 1;
		}
	}
	return 0;
}

/* the planned writes, every one read back where the hardware keeps it; 0 on, < 0 refused (and undone) */
static inline int
usbh_smmu_on(struct usbh_smmu *s, uint64_t table_pa)
{
	vm_offset_t cb = usbh_cb(s, s->bank), gr1 = s->g + s->page;

	if (s->f_cba2r != 1) {
		wr(gr1 + 0x800 + 4 * s->bank, 1);                       /* CBA2R: AArch64 descriptors */
		dsb();
		if (rd(gr1 + 0x800 + 4 * s->bank) != 1) {
			return -20;
		}
	}
	if (((s->f_cbar >> 16) & 3) != 1) {
		wr(gr1 + 4 * s->bank, USBH_CBAR_OURS);                  /* CBAR: stage 1, stage 2 bypass */
		dsb();
		if (rd(gr1 + 4 * s->bank) != USBH_CBAR_OURS) {
			return -21;
		}
	}
	wr(cb + 0x10, 2u | 7u << 15);                                   /* TCR2: 40-bit output, upstream sign extension */
	wr(cb + 0x20, (uint32_t)table_pa);                              /* TTBR0 */
	wr(cb + 0x24, (uint32_t)(table_pa >> 32) | s->asid << 16);
	wr(cb + 0x30, 28u | 1u << 8 | 1u << 10 | 3u << 12 | 1u << 23);  /* T0SZ 28, walks WB inner shareable, 4 KiB, no TTBR1 */
	wr(cb + 0x38, 0xffu);                                           /* MAIR0: attribute 0 Normal write-back */
	wr(cb + 0x3c, 0);
	dsb();
	wr(cb + 0x610, s->asid);                                        /* TLBIASID, TLBSYNC */
	wr(cb + 0x7f0, 0);
	dsb();
	(void)usbh_wait_clear(cb + 0x7f4, 1);
	wr(cb + 0x58, rd(cb + 0x58));                                   /* FSR: old faults cleared */
	wr(cb + 0x0, 1u | 1u << 1 | 1u << 2 | 1u << 5 | 1u << 12);      /* SCTLR: M, TRE, AFE, CFRE, ASIDPNE */
	dsb();
	if (!(rd(cb) & 1) || rd(cb + 0x20) != (uint32_t)table_pa) {
		wr(cb + 0x0, s->f_sctlr);
		dsb();
		return -22;
	}
	if (s->how == 2 || s->how == 3) {
		wr(s->g + 0xc00 + 4 * s->smr, s->bank);                 /* S2CR: translate to the bank, then the match */
		dsb();
		if (s->how == 2) {
			wr(s->g + 0x800 + 4 * s->smr, 1u << 31 | USBH_SID);
			dsb();
		}
		if ((rd(s->g + 0xc00 + 4 * s->smr) & 0x300ffu) != s->bank ||
		    (s->how == 2 && rd(s->g + 0x800 + 4 * s->smr) != (1u << 31 | USBH_SID))) {
			wr(s->g + 0x800 + 4 * s->smr, s->f_smr);        /* not taken (the hypervisor vets SMRs): put back */
			wr(s->g + 0xc00 + 4 * s->smr, s->f_s2cr);
			wr(cb + 0x0, s->f_sctlr);
			dsb();
			return -23;
		}
	}
	s->on = 1;
	return 0;
}

/* the controller has stopped (no DMA): translation off, the TLB flushed, the route as found */
static inline void
usbh_smmu_off(struct usbh_smmu *s)
{
	vm_offset_t cb = usbh_cb(s, s->bank);

	if (!s->on) {
		return;
	}
	if (s->how == 2 || s->how == 3) {
		wr(s->g + 0x800 + 4 * s->smr, s->f_smr);
		wr(s->g + 0xc00 + 4 * s->smr, s->f_s2cr);
		dsb();
	}
	wr(cb + 0x0, s->f_sctlr & ~1u);
	dsb();
	wr(cb + 0x610, s->asid);
	wr(cb + 0x7f0, 0);
	dsb();
	(void)usbh_wait_clear(cb + 0x7f4, 1);
	wr(cb + 0x58, rd(cb + 0x58));
	dsb();
	s->on = 0;
}

/* a fault of the context since it was turned on: FSR, FAR (FSR bits 10:9 are the format) */
static inline uint32_t
usbh_smmu_fsr(const struct usbh_smmu *s)
{
	return s->on ? rd(usbh_cb(s, s->bank) + 0x58) & ~0x600u : 0;
}

#endif /* HAKIOS_ICELAND_USBH_SMMU_H */
