/*
 * The native UFS path's pure logic (iceufs_native=1, hakios_iceland_ufs.c): which tags a request takes, how a range is
 * cut into commands, how a PRDT is built, and what happens after a command ends (the recovery state machine). No
 * hardware, no locks, no kernel calls: the same text is compiled by the kernel and by the host test
 * (tools/tests/iceufs_nat). Everything here is static inline; the caller holds whatever lock the state needs.
 *
 * From the iPadOS UFS bench of 2 Nov 2026 (w152-w156: own 32-slot list, queued tags 1..31, UTRLCLR recovery and the
 * bounded read retries of 155ub), brought over for macOS by lane B (23 Nov 2026).
 */
#ifndef HAKIOS_ICELAND_UFS_NAT_H
#define HAKIOS_ICELAND_UFS_NAT_H

#define NAT_SLOTS               32u             /* UFSHCI legacy doorbell: CAP.NUTRS + 1 = 32 on this host */
#define NAT_QD_MOST             31u             /* tags 1..31 are the queue's; tag 0 is run()'s (one command at a time) */
#define NAT_TRIES               3u              /* a read is tried at most 3 times (155ub: 2 retries); a write once */
#define NAT_PRDT_MOST           128u            /* PRDT entries in a command descriptor (U-Boot's layout) */
#define NAT_SEG                 (256u * 1024u)  /* UFSHCI: a PRDT entry's byte count has 18 bits */

/* the tag bits a queue of depth qd may use: 1..qd (never 0) */
static inline uint32_t
nat_allowed(uint32_t qd)
{
	if (qd == 0) {
		return 0;
	}
	if (qd >= NAT_QD_MOST) {
		return 0xfffffffeu;
	}
	return ((1u << qd) - 1u) << 1;
}

/*
 * Up to `want` free tags of a queue of depth qd taken: their bits set in *busy, their numbers in tags[] (lowest first);
 * how many. 0 when none is free (the caller sleeps until a tag is given back).
 */
static inline uint32_t
nat_take(uint32_t *busy, uint32_t qd, uint32_t want, uint32_t tags[NAT_SLOTS])
{
	uint32_t free_tags = ~*busy & nat_allowed(qd), n = 0;

	while (free_tags != 0 && n < want && n < NAT_QD_MOST) {
		uint32_t t = (uint32_t)__builtin_ctz(free_tags);

		free_tags &= free_tags - 1;
		*busy |= 1u << t;
		tags[n++] = t;
	}
	return n;
}

/* tags given back (a stuck tag is never given back: the controller still owns its slot) */
static inline void
nat_give(uint32_t *busy, uint32_t mask)
{
	*busy &= ~mask;
}

/* commands of at most `cap` blocks a range of `blocks` blocks needs */
static inline uint64_t
nat_chunks(uint64_t blocks, uint32_t cap)
{
	return cap == 0 ? 0 : (blocks + cap - 1) / cap;
}

/* the next command's blocks */
static inline uint32_t
nat_chunk(uint64_t blocks, uint32_t cap)
{
	return blocks < cap ? (uint32_t)blocks : cap;
}

/*
 * One piece of memory (physical address pa, chunk bytes) added to a PRDT in its UFSHCI form (dword 0/1 the address,
 * dword 3 the byte count - 1): merged into the entry before when it continues it and stays within NAT_SEG, else a new
 * entry. false when a new entry is needed and the table is full (or the address is 0: no physical page).
 */
static inline bool
nat_prdt_add(uint32_t *table, uint32_t *n, uint64_t pa, uint32_t chunk)
{
	uint32_t *p = *n ? table + 4 * (*n - 1) : NULL;

	if (pa == 0 || chunk == 0) {
		return false;
	}
	if (p != NULL && ((uint64_t)p[1] << 32 | p[0]) + p[3] + 1 == pa && p[3] + 1 + chunk <= NAT_SEG) {
		p[3] += chunk;
		return true;
	}
	if (*n == NAT_PRDT_MOST) {
		return false;
	}
	p = table + 4 * *n;
	p[0] = (uint32_t)pa;
	p[1] = (uint32_t)(pa >> 32);
	p[2] = 0;
	p[3] = chunk - 1;
	(*n)++;
	return true;
}

/*
 * After a command: the recovery state machine (155ub's rules, per command).
 *   done     the doorbell bit cleared by itself within the deadline (the 2 s wait and its last sample)
 *   cleared  it did not, and UTRLCLR cleared the slot within 100 ms
 *   ocs      the descriptor's overall command status; response / status: the response UPIU's bytes 6 and 7
 *   sense    the sense key (response UPIU byte 36, low nibble)
 *   write    the command moves data to the device; tries: how many times it has been rung, this one included
 * NAT_OK it is done; NAT_RETRY ring it again (reads only, transient causes only, at most NAT_TRIES in all); NAT_FAIL give
 * up, the slot is free; NAT_DEAD the slot is stuck: the tag is kept and the whole path stops (the driver's `dead`).
 */
enum nat_end { NAT_OK, NAT_RETRY, NAT_FAIL, NAT_DEAD };

/* sense keys worth a retry: NOT READY, MEDIUM ERROR, HARDWARE ERROR, UNIT ATTENTION, ABORTED COMMAND */
static inline bool
nat_sense_transient(uint8_t key)
{
	return key == 0x2 || key == 0x3 || key == 0x4 || key == 0x6 || key == 0xb;
}

static inline enum nat_end
nat_judge(bool done, bool cleared, uint8_t ocs, uint8_t response, uint8_t status, uint8_t sense, bool write,
    uint32_t tries)
{
	bool transient;

	if (!done && !cleared) {
		return NAT_DEAD;
	}
	if (done && ocs == 0 && response == 0 && status == 0) {
		return NAT_OK;
	}
	if (!done) {
		transient = true;                       /* a cleared timeout */
	} else if (ocs != 0) {
		transient = true;                       /* the controller's error */
	} else {
		transient = nat_sense_transient(sense & 0xf);
	}
	return transient && !write && tries < NAT_TRIES ? NAT_RETRY : NAT_FAIL;
}

#endif /* HAKIOS_ICELAND_UFS_NAT_H */
