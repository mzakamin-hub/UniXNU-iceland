/*
 * The OnePlus Pad 4's (iceland, SM8850P "kaanapali") audio DSP (ADSP, "lpass"): started and stopped again, nothing
 * else -- the base for the sensor hub and sound. Only with boot-arg icedsp=N; without it nothing here is touched.
 *
 * The images come from U-Boot (armed with iceland.xnu=rootdsp: env xnu_fw, patch 0021), which loads adsp.mbn and
 * adsp_dtb.mbn from the Fedora root (Linux's own copies, /fedora-root/usr/lib/firmware/updates/qcom/kaanapali/iceland/)
 * to 0x890000000 / 0x893000000, outside the kernel's window, and tells the loader "adspfw=<pa>,<size>
 * adspdtb=<pa>,<size>"; the loader reserves and writes them back and publishes them in /chosen: "hakios,adsp-fw" and
 * "hakios,adsp-dtb", each two
 * 64-bit words {physical address, size}. They are single-file ELF32 images (.mbn): program header 0 the ELF header,
 * the last one the hash segment (flags bits 24-26 = 2), the rest loadable and relocatable (bit 27).
 *
 * Every value is the Pad's own (q90t tree):
 *   kaanapali.dtsi    remoteproc_adsp: remoteproc@6800000 "qcom,kaanapali-adsp-pas", "qcom,sm8550-adsp-pas";
 *                     memory-region adspslpi@a1400000 (0x5000000) and q6-adsp-dtb@a1380000 (0x80000); power-domains
 *                     lcx, lmx; qcom,qmp = aoss_qmp (power-management@c300000, IPCC client AOP 0 signal 0);
 *                     smp2p-adsp: qcom,smem <443>, <429> (theirs, ours), local 0, remote 2, IPCC client LPASS (3)
 *                     signal SMP2P (2), entries "master-kernel" (ours: bit 0 stop) and "slave-kernel" (theirs: 0
 *                     fatal, 1 ready, 2 handover, 3 stop-ack); smem@81d00000 (hwlock tcsr_mutex 3:
 *                     hwlock@1f40000, stride 0x1000); aop-cmd-db@81c60000; apps_rsc: drv-2 at 0x18920000,
 *                     tcs-offset 0xd00, ACTIVE_TCS first (TCS 0)
 *   qcom_q6v5_pas.c   sm8550_adsp_resource: pas_id 1, dtb_pas_id 0x24, crash reason item 423, load_state "adsp",
 *                     proxy power domains lcx / lmx (voted to their highest level: dev_pm_genpd_set_performance_state
 *                     INT_MAX); the order: dtb loaded (init image + mem setup + segments), then at start "load_state
 *                     on", the rails, dtb auth-and-reset, the main image loaded, its auth-and-reset, "ready" waited
 *                     for (5 s); handover = the rails given back; stop = our "stop" bit, stop-ack, PAS shutdown
 *   qcom_scm.c        PAS init image (2/1, value + buffer: a contiguous page, the hypervisor makes the SHM bridge),
 *                     mem setup (2/2), auth and reset (2/5), shutdown (2/6); SIP, SMC64
 *   qcom_mdt_loader.c metadata = ELF header + program headers + hash segment; mem setup (min paddr .. aligned max);
 *                     segment i at region + (paddr - min paddr), zeroes to memsz
 *   rpmh-rsc.c        layout v3 (RSC_DRV_ID >> 16 & 0xff >= 3); cmd-db.c; qcom_aoss.c (QMP v1, 64-byte messages)
 * The method follows HakiOS's redwood_adsp.c (steps 1-7 and the stop); no value of it is used.
 *
 *   icedsp=1..6: six levels, each adding the next riskier kind of access (see icedsp_thread): 1 RAM only, 2 reads,
 *             3 CE0 vote + TZ for the dtb image, 4 both images loaded (not started), 5 + the power path up and down,
 *             6 the start, watched, held and stopped. (Re-split after run ipad16 hung the tablet at the old 3.)
 *   Progress marks on the panel (mark_draw): a photo tells the step even when the log is lost.
 * Lines go to the kernel log, prefixed "icedsp:".
 */
#include <kern/clock.h>
#include <kern/debug.h>                 /* panic_active, kernel_debugger_entry_count (item 7's panic bound) */
#include <kern/locks.h>
#include <kern/kalloc.h>
#include <machine/machine_routines.h>   /* ml_get_interrupts_enabled */
#include <kern/thread.h>
#include <kern/sched_prim.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <vm/memory_types.h>
#include <vm/vm_kern.h>
#include <vm/vm_kern_xnu.h>
#include <pexpert/pexpert.h>
#include <pexpert/device_tree.h>
#include <sys/systm.h>
#include <sys/vnode.h>
#include <sys/vnode_internal.h>
#include <sys/kauth.h>
#include <sys/proc.h>
#include <sys/fcntl.h>
#include <sys/sysctl.h>
#include <sys/redwood_audio.h>
#include <kern/startup.h>
#include <libkern/zlib.h>
#include <libkern/crypto/sha2.h>
#include "hakios_iceland_adsp.h"

extern uint32_t psci_smp_hvc;          /* osfmk/arm64/psci_smp.c: 1 = QEMU's virt, not the Pad */

/*
 * The kits' result lines also go straight into the loader's log (loader_log_line, osfmk/arm64/loader_return.c) as
 * "icekit: ...": in the ESP-pack runs of 31 Oct (17q3, 21b, 22c) the kernel's printf lines stopped reaching the
 * loader's log about 52-54 s after the start (the message buffer's copy ends there too), so 21b's sound and 22c's
 * FastRPC lines after that were lost. Only the kits' own lines (snd / frpc / mic / tone / c2 / amp / audio), not the
 * GLINK / GPR traffic; "icekit: " starts with "ice", so the loader also keeps them through a ring wrap.
 */
extern void loader_log_line(const char *line);
/* kit2 QUIET8 (osfmk/arm64/loader_return.c): icequiet family 0x10 = no second copy (about 1,100 lines at every boot) */
extern uint32_t hakios_icequiet(uint32_t family);
static void kit_line(const char *prefix, const char *fmt, ...) __printflike(2, 3);

static void
kit_line(const char *prefix, const char *fmt, ...)
{
	static const char *const kits[] = { "snd: ", "frpc: ", "tone: ", "c2: ", "amp: ", "audio: " };
	char line[400];
	int n;
	va_list ap;
	bool kit = strcmp(prefix, "mic: ") == 0;

	n = snprintf(line, sizeof(line), "%s", prefix);
	va_start(ap, fmt);
	(void)vsnprintf(line + n, sizeof(line) - (size_t)n, fmt, ap);
	va_end(ap);
	printf("%s", line);
	for (size_t i = 0; !kit && i < sizeof(kits) / sizeof(kits[0]); i++) {
		kit = strncmp(line + n, kits[i], strlen(kits[i])) == 0;
	}
	if (kit && !hakios_icequiet(0x10u)) {
		char out[420];

		snprintf(out, sizeof(out), "icekit: %s", line);
		loader_log_line(out);
	}
}
#define say(...) kit_line("icedsp: ", __VA_ARGS__)
/* SLP0 (SLEEPPOWER Phase 0, 12 Dec): read-only survey lines, prefix "slp0: " (sleepdesign/PHASE0.md) */
#define slp0say(...) kit_line("slp0: ", __VA_ARGS__)
/* per-message lines (GLINK / GPR traffic), left out while the tone's buffers stream (level D: g_quiet) */
static bool g_quiet;
/* ... and, with iceadsp=1, from the service's READY on: a stream is thousands of packets */
static bool g_svc_quiet;
/* the run's end (hakios_iceland_adsp_stop / _quiesce): every long loop of the kit and the service looks at it */
static volatile uint32_t adsp_stop_req;
struct gchan;
static bool audio_tone(struct gchan *apps, uint32_t mode, uint32_t audio, uint32_t smmu);
static uint64_t snd_again(uint64_t began);      /* P123-95: when the sound service starts again after a failure */
static void dsp_stop_first(void);       /* STAB (B-S2): icedsp_stopfirst=1, before the GLINK CLOSEs */
#define chat(...) do { if (!g_quiet && !g_svc_quiet) { say(__VA_ARGS__); } } while (0)
/*
 * P123-95: a line that would come again with every sound, now that the sound service has no end: only when something is not as it
 * should be, or with icequiet=0 (family 0x100, the repeating traces; the test boots' mask 0xf8 leaves it on as well).
 */
#define say_if(wrong, ...) do { if ((wrong) || !hakios_icequiet(0x100u)) { say(__VA_ARGS__); } } while (0)
static volatile int ice_snd_live;       /* the sound service's loop runs: kern.icesnd_live */
#define LESSER(a, b) ((a) < (b) ? (a) : (b))
#define GREATER(a, b) ((a) > (b) ? (a) : (b))

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern vm_offset_t ml_io_map_unmappable(vm_offset_t phys_addr, vm_size_t size, unsigned int flags);
extern void ml_io_unmap(vm_offset_t addr, vm_size_t sz);
extern uint64_t kvtophys(vm_offset_t va);
/* K4b (R34): the AOP mailbox's and the SMEM allocator's locks, shared with redwood_wifi.c until it went: this file's own */
static LCK_GRP_DECLARE(redwood_shared_lck_grp, "iceland-aop-smem");
static LCK_MTX_DECLARE(redwood_aop_mailbox_lock, &redwood_shared_lck_grp);
static LCK_MTX_DECLARE(redwood_smem_alloc_lock, &redwood_shared_lck_grp);
extern processor_t thread_bind(processor_t processor);
extern processor_t cpu_to_processor(int cpu);
extern int ml_get_max_cpu_number(void);
extern wait_result_t thread_block(thread_continue_t continuation);
/* the LLCC island's words, read only, when the DSP goes fatal (hakios_iceland_llcc.c); the IPCC doorbells by interrupt
 * (hakios_iceland_ipcc.c, icedsp_irq=1, off by default) */
extern void hakios_iceland_llcc_island_look(const char *when);
extern bool hakios_iceland_ipcc_start(void);
extern void hakios_iceland_ipcc_dsp_wait(uint32_t poll_ms, bool idle, bool (*pending)(void));
extern void hakios_iceland_ipcc_dsp_kick(void);
extern void hakios_iceland_ipcc_off(bool quiet);

void hakios_iceland_adsp_init(void);

/*
 * STAB (C-S4): one 32-bit ldr / str with the address in a register, as hakios_iceland_camera.c (965d813d) and
 * osfmk/arm64/gic_v3_irq.c (sheng's GICD rule, ArmCpu a2c5dd3 ArmCpu.cpp:166-200). A plain volatile dereference may compile to
 * a post-indexed or pair access, which Gunyah's emulated windows (the apps SMMU's GR0 this file also maps) cannot decode
 * without an instruction syndrome: install-6.8.7's camera abort (esr 0x96000010, `ldr w13, [x12], #4`).
 */
static inline uint32_t
rd(vm_offset_t a)
{
	uint32_t v;

	__asm__ volatile ("ldr %w0, [%1]" : "=r" (v) : "r" (a) : "memory");
	return v;
}

static inline void
wr(vm_offset_t a, uint32_t v)
{
	__asm__ volatile ("str %w0, [%1]" : : "r" (v), "r" (a) : "memory");
}

static inline void
settle(void)
{
	__asm__ volatile ("dsb sy" ::: "memory");
}

static void
sleep_ms(uint32_t ms)
{
	delay_for_interval(ms, NSEC_PER_MSEC);
}

static uint64_t
now_us(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000;
}

/*
 * A3 iceaud_heal (draft, default ON; boot-arg iceaud_heal=0 turns it off): the playback (tone_FE) session state.
 * READY (0, the zero-init state) -> LOST when an existing detection already logged/counted a failure (the DSP
 * fatal / GLINK broken edges, a GPR answer timeout, a full GLINK fifo with no intent free, a failed amp write
 * (amp_write_fails)); -> UNDO_PENDING only inside the next stream open,
 * where tone_fe_close's existing STOP/CLOSE undo runs, the amps are re-probed with tone_amps_prepare(), and
 * tone_fe_open's GRAPH_OPEN is the rebuild; READY again on success, LOST on failure. A failure while
 * UNDO_PENDING leaves the state for that open's own verdict (iceaud_heal_mark_lost only fires from READY).
 * No new detection, no new GPR message and no timeout is changed (the GPR waits stay 2 s; the only 5 s wait
 * nearby is dsp_stop's SMP2P stop-ack, not GPR). Method: yz 89df2fcc + af28893f (BSD-2-Clause-Patent),
 * written fresh here; values ours (TFA9865 amplifiers, this file's tone_fe graph and amp helpers).
 * Zero-init statics only.
 */
enum { ICEAUD_HEAL_READY, ICEAUD_HEAL_LOST, ICEAUD_HEAL_UNDO };
static uint32_t iceaud_heal_state, iceaud_heal_arg_seen, iceaud_heal_arg_on, iceaud_heal_try_head;
static uint64_t iceaud_heal_tries[3];	/* last rebuild attempts (now_us): at most 3 in a minute */

static bool
iceaud_heal_on(void)
{
	if (!iceaud_heal_arg_seen) {
		uint32_t w = 0;
		bool present = PE_parse_boot_argn("iceaud_heal", &w, sizeof(w));

		iceaud_heal_arg_on = !(present && w == 0);	/* built-in default ON; iceaud_heal=0 off */
		iceaud_heal_arg_seen = 1;
	}
	return iceaud_heal_arg_on != 0;
}

static void
iceaud_heal_mark_lost(void)
{
	if (iceaud_heal_state == ICEAUD_HEAL_READY) {
		iceaud_heal_state = ICEAUD_HEAL_LOST;
	}
}

/*
 * ---- progress marks on the panel ----------------------------------------------------------------------------------
 * A row of 25 squares (104 px, every 130 px from x 96, y 160 to 264 of the panel; the native landscape frame, upright
 * in the keyboard case), one per step below. Dark grey: not reached; YELLOW: under way (the last yellow one is where it
 * stuck); green: done; red: failed (the kit stopped there cleanly). Drawn at once before and after each step and
 * redrawn every 300 ms by a thread of its own (iOS draws over them), so a photo tells the step even with no log.
 * Boot-arg icedsp_marks=0: none.
 */
#include <console/video_console.h>
extern struct vc_info vinfo;            /* the boot framebuffer, as the text console knows it */

enum {
	M_PARSE = 1,            /* /chosen and the images' ELF headers (RAM only) */
	M_SMEM,                 /* SMEM partition, the DSP's SMP2P item, last words, cmd-db (reads) */
	M_RSC_AOSS,             /* the RSC's id and TCS 0, the AOSS mailbox (reads) */
	M_CE_UP,                /* RPMh: the crypto engine's bus vote (CE0) */
	M_DTB_INIT,             /* TZ PAS init image, adsp_dtb.mbn */
	M_DTB_MEM,              /* TZ PAS mem setup, adsp_dtb.mbn */
	M_DTB_COPY,             /* adsp_dtb.mbn copied into q6-adsp-dtb@a1380000 and read back */
	M_ITEM,                 /* our SMP2P item 429 (SMEM write under the hardware lock), the DSP rung */
	M_AOSS_ON,              /* RPMh LP0 (LPASS's bus to DDR), then AOSS "load_state adsp on" */
	M_RAILS_UP,             /* RPMh lcx / lmx at their highest level */
	M_DTB_AUTH,             /* TZ auth and reset, adsp_dtb.mbn */
	M_MAIN_INIT,            /* TZ PAS init image, adsp.mbn */
	M_MAIN_MEM,             /* TZ PAS mem setup, adsp.mbn */
	M_MAIN_COPY,            /* adsp.mbn copied into adspslpi@a1400000 and read back */
	M_MAIN_AUTH,            /* TZ auth and reset, adsp.mbn: the DSP starts */
	M_READY,                /* waiting for "ready" (10 s) and the hold */
	M_STOP,                 /* our stop bit, the DSP's stop-ack */
	M_SHUTDOWN,             /* TZ PAS shutdown (main, dtb) */
	M_POWER_DOWN,           /* AOSS "off", rails and CE0 given back */
	M_DONE,                 /* the kit has finished (green) */
	M_GLINK,                /* levels 7-9: GLINK over SMEM with the DSP (version; 8: our channels open) -- right of "done" */
	M_QRTR,                 /* level 9: QRTR HELLO both ways and the DSP's services listed */
	M_GPR,                  /* level 10: GPR on adsp_apps: the APM's state, then PRM */
	M_SNS,                  /* level 11: sensors over SNS (service 400): SUIDs, accel samples */
	M_AUDIO,                /* iceaudio=1: audio level C1, the speakers' back end running silence; icetone: level D */
	MARKS = M_AUDIO
};
enum { MARK_NONE, MARK_BUSY, MARK_OK, MARK_FAIL };
static volatile uint8_t marks[MARKS + 1];
static bool marks_on;

static void
mark_draw(void)
{
	static const uint32_t colour[] = { 0x00303030, 0x00ffff00, 0x0000ff00, 0x00ff0000 };   /* 0xXXRRGGBB */

	if (!marks_on || vinfo.v_baseaddr == 0 || vinfo.v_depth != 32 || vinfo.v_width < 96 + MARKS * 130 ||
	    vinfo.v_height < 264) {
		return;
	}
	for (unsigned i = 1; i <= MARKS; i++) {
		uint32_t c = colour[marks[i] & 3], x0 = 96 + (i - 1) * 130;

		for (uint32_t y = 160; y < 264; y++) {
			volatile uint32_t *row = (volatile uint32_t *)(vinfo.v_baseaddr + (vm_offset_t)y * vinfo.v_rowbytes) + x0;

			for (uint32_t x = 0; x < 104; x++) {
				row[x] = c;
			}
		}
	}
	__asm__ volatile ("dsb sy" ::: "memory");
}

static void
mark(unsigned step, uint8_t state)
{
	static const char *const what[] = { "-", "under way", "done", "FAILED" };

	if (step == 0 || step > MARKS) {
		return;
	}
	marks[step] = state;
	say("mark %u: %s\n", step, what[state & 3]);
	mark_draw();
}

static void
mark_thread(__unused void *parameter, __unused wait_result_t result)
{
	for (;;) {
		mark_draw();
		delay_for_interval(300, NSEC_PER_MSEC);
	}
}

/* ---- the Pad's values ---------------------------------------------------------------------------------------- */

#define SMEM_PHYS               0x81d00000UL
#define SMEM_SIZE               0x00200000u
#define HOST_APPS               0
#define HOST_ADSP               2
#define SMEM_CANARY             0xa5a5
#define ITEM_SMP2P_THEIRS       443
#define ITEM_SMP2P_OURS         429
#define ITEM_CRASH_REASON       423
#define MUTEX_PHYS              0x01f43000UL    /* tcsr_mutex lock 3 */
#define MUTEX_APPS              1
#define IPCC_PHYS               0x01106000UL
#define IPCC_SEND_ID            0x0c
#define IPCC_CLIENT_AOP         0
#define IPCC_CLIENT_LPASS       3
#define IPCC_SIGNAL_QMP         0
#define IPCC_SIGNAL_SMP2P       2
#define AOSS_PHYS               0x0c300000UL
#define CMD_DB_PHYS             0x81c60000UL
#define CMD_DB_SIZE             0x20000UL
#define RSC_PHYS                0x18920000UL    /* apps_rsc drv-2 */
#define TCS_BASE                0xd00
#define ADSP_MEM                0xa1400000UL
#define ADSP_MEM_SIZE           0x5000000UL
#define DTB_MEM                 0xa1380000UL
#define DTB_MEM_SIZE            0x80000UL
#define PAS_ADSP                1
#define PAS_ADSP_DTB            0x24

static vm_offset_t smem, ipcc, aoss, rsc, mutex;
static const uint8_t *cmd_db;

/* ---- shared memory ------------------------------------------------------------------------------------------- */

struct toc_entry {
	uint32_t offset, size, flags;
	uint16_t host0, host1;
	uint32_t cacheline, reserved[7];
};
struct partition_header {
	uint8_t magic[4];
	uint16_t host0, host1;
	uint32_t size, free_uncached, free_cached, reserved[3];
};
struct item_header {
	uint16_t canary, item;
	uint32_t size;
	uint16_t padding_data, padding_header;
	uint32_t reserved;
};

static void
peek(uint32_t offset, void *to, uint32_t size)
{
	for (uint32_t i = 0; i < size; i++) {
		((uint8_t *)to)[i] = offset + i < SMEM_SIZE ? *(volatile uint8_t *)(smem + offset + i) : 0;
	}
}

static void
poke(uint32_t offset, uint32_t value)
{
	wr(smem + offset, value);
	settle();
}

static uint32_t part_offset, part_cacheline;

static bool
find_partition(void)
{
	uint8_t magic[4];
	uint32_t count;

	peek(SMEM_SIZE - 0x1000, magic, 4);
	count = rd(smem + SMEM_SIZE - 0x1000 + 8);
	if (memcmp(magic, "$TOC", 4) != 0 || count > 64) {
		return false;
	}
	for (uint32_t i = 0; i < count; i++) {
		struct toc_entry e;
		struct partition_header h;

		peek(SMEM_SIZE - 0x1000 + 32 + i * (uint32_t)sizeof(e), &e, sizeof(e));
		if (e.offset == 0 || !((e.host0 == HOST_APPS && e.host1 == HOST_ADSP) || (e.host0 == HOST_ADSP &&
		    e.host1 == HOST_APPS))) {
			continue;
		}
		peek(e.offset, &h, sizeof(h));
		if ((uint64_t)e.offset + e.size > SMEM_SIZE - 0x1000 || memcmp(h.magic, "$PRT", 4) != 0 || h.size != e.size) {
			return false;
		}
		part_offset = e.offset;
		part_cacheline = e.cacheline;
		return true;
	}
	return false;
}

/* an item of partition 0/2 (or, when `global`, of the global one: hosts 0xfffe), its place and size; 0 if absent */
static uint32_t
find_item_in(uint32_t partition, uint32_t cacheline, uint32_t want, uint32_t *size, char *list, size_t list_size)
{
	struct partition_header h;
	struct item_header e;
	uint32_t at, found = 0;
	int n = 0;

	if (partition == 0) {
		return 0;
	}
	peek(partition, &h, sizeof(h));
	if (h.free_uncached > h.size || h.free_cached > h.size) {
		return 0;
	}
	for (at = sizeof(h); at + sizeof(e) <= h.free_uncached;) {
		peek(partition + at, &e, sizeof(e));
		if (e.canary != SMEM_CANARY || e.size > h.size) {
			break;
		}
		if (list != NULL && n < (int)list_size - 16) {
			n += snprintf(list + n, list_size - (size_t)n, " %u", e.item);
		}
		if (e.item == want && found == 0) {
			found = partition + at + (uint32_t)sizeof(e) + e.padding_header;
			*size = e.size - e.padding_data;
		}
		at += (uint32_t)sizeof(e) + e.padding_header + e.size;
	}
	if (cacheline != 0 && !(cacheline & (cacheline - 1))) {
		uint32_t back = ((uint32_t)sizeof(e) + cacheline - 1) & ~(cacheline - 1);

		for (at = h.size - back; at > h.free_cached && at < h.size;) {
			peek(partition + at, &e, sizeof(e));
			if (e.canary != SMEM_CANARY || e.size > at) {
				break;
			}
			if (list != NULL && n < (int)list_size - 16) {
				n += snprintf(list + n, list_size - (size_t)n, " %uc", e.item);
			}
			if (e.item == want && found == 0) {
				found = partition + at - e.size;
				*size = e.size - e.padding_data;
			}
			if (e.size + back > at) {
				break;
			}
			at -= e.size + back;
		}
	}
	return found;
}

static uint32_t
find_item(uint32_t want, uint32_t *size)
{
	return find_item_in(part_offset, part_cacheline, want, size, NULL, 0);
}

/* qcom_smem_alloc_private: an uncached item at the partition's mark, under the hardware lock */
static bool
alloc_item(uint32_t item, uint32_t bytes)
{
	struct partition_header h;
	struct item_header e;
	uint32_t size = (bytes + 7) & ~7u, need = (uint32_t)sizeof(e) + size, at, owner = 0;
	bool made = false;

	lck_mtx_lock(&redwood_smem_alloc_lock);
	for (uint32_t ms = 0; ms <= 1000; ms++) {
		wr(mutex, MUTEX_APPS);
		owner = rd(mutex);
		if (owner == MUTEX_APPS) {
			break;
		}
		sleep_ms(1);
	}
	if (owner != MUTEX_APPS) {
		say("the SMEM lock is held by %u for a second: item %u not made\n", owner, item);
		lck_mtx_unlock(&redwood_smem_alloc_lock);
		return false;
	}
	peek(part_offset, &h, sizeof(h));
	for (at = sizeof(h); at < h.free_uncached && h.free_uncached <= h.free_cached;) {
		peek(part_offset + at, &e, sizeof(e));
		if (e.canary != SMEM_CANARY || e.item == item || e.size > h.size) {
			break;
		}
		at += (uint32_t)sizeof(e) + e.padding_header + e.size;
	}
	if (at != h.free_uncached || at + need > h.free_cached) {
		say("partition 0/2: entries end at +%#x, mark +%#x, cached mark +%#x: item %u not made\n", at, h.free_uncached,
		    h.free_cached, item);
	} else {
		poke(part_offset + at, SMEM_CANARY | item << 16);
		poke(part_offset + at + 4, size);
		poke(part_offset + at + 8, size - bytes);
		poke(part_offset + at + 12, 0);
		poke(part_offset + __offsetof(struct partition_header, free_uncached), at + need);
		made = true;
	}
	wr(mutex, 0);
	lck_mtx_unlock(&redwood_smem_alloc_lock);
	return made;
}

/* ---- SMP2P ---------------------------------------------------------------------------------------------------- */

struct smp2p {
	uint32_t magic, version;
	uint16_t local, remote, total, valid;
	uint32_t flags;
	struct {
		char name[16];
		uint32_t value;
	} entry[16];
};
#define SMP2P_MAGIC             0x504d5324
#define SMP2P_AT_VERSION        4
#define SMP2P_AT_HOSTS          8
#define SMP2P_AT_COUNTS         12
#define SMP2P_AT_NAME(i)        (20 + 20 * (i))
#define SMP2P_AT_VALUE(i)       (36 + 20 * (i))
#define DSP_FATAL               (1u << 0)
#define DSP_READY               (1u << 1)
#define DSP_HANDOVER            (1u << 2)
#define DSP_STOP_ACK            (1u << 3)

static uint32_t their_item, our_item;

static bool
their_words(struct smp2p *w)
{
	uint32_t size = 0;

	if (their_item == 0) {
		their_item = find_item(ITEM_SMP2P_THEIRS, &size);
		if (their_item == 0 || size < sizeof(*w)) {
			their_item = 0;
			return false;
		}
	}
	peek(their_item, w, sizeof(*w));
	return w->magic == SMP2P_MAGIC;
}

static uint32_t
slave_kernel(const struct smp2p *w)
{
	for (unsigned i = 0; i < w->valid && i < 16; i++) {
		if (strncmp(w->entry[i].name, "slave-kernel", 16) == 0) {
			return w->entry[i].value;
		}
	}
	return 0;
}

/*
 * P123-96: has the DSP crashed? Its fatal bit as it is now: one read of shared memory, from any thread. (g_broken does not say
 * so: only rubbish in the GLINK fifo sets it, and a DSP that crashes leaves none behind.)
 */
static bool
dsp_fatal(void)
{
	static uint32_t at;             /* where its "slave-kernel" word is: found once, the item stays where it is */
	struct smp2p w;

	if (at == 0 && their_words(&w)) {
		for (unsigned i = 0; i < w.valid && i < 16; i++) {
			if (strncmp(w.entry[i].name, "slave-kernel", 16) == 0) {
				at = their_item + SMP2P_AT_VALUE(i);
				break;
			}
		}
	}
	return at != 0 && (rd(smem + at) & DSP_FATAL) != 0;
}

static void
show_words(const char *what, const struct smp2p *w)
{
	char line[256];
	int n = 0;

	line[0] = 0;
	for (unsigned i = 0; i < w->valid && i < 16 && n < (int)sizeof(line) - 40; i++) {
		n += snprintf(line + n, sizeof(line) - (size_t)n, " %.16s=%#x;", w->entry[i].name, w->entry[i].value);
	}
	say("%s: SMP2P v%u features %#x, %u -> %u, flags %#x, %u/%u entries:%s\n", what, w->version & 0xff, w->version >> 8,
	    w->local, w->remote, w->flags, w->valid, w->total, line);
}

static void
crash_reason(void)
{
	char text[81];
	uint32_t size = 0, at = find_item(ITEM_CRASH_REASON, &size);

	if (at == 0) {
		uint32_t global = 0, cacheline = 0;

		/* (Linux looks in the global partition too: the table's entry with hosts 0xfffe) */
		for (uint32_t i = 0, count = rd(smem + SMEM_SIZE - 0x1000 + 8); i < count && i < 64; i++) {
			struct toc_entry e;

			peek(SMEM_SIZE - 0x1000 + 32 + i * (uint32_t)sizeof(e), &e, sizeof(e));
			if (e.host0 == 0xfffe && e.host1 == 0xfffe) {
				global = e.offset;
				cacheline = e.cacheline;
			}
		}
		at = find_item_in(global, cacheline, ITEM_CRASH_REASON, &size, NULL, 0);
	}
	if (at == 0 || size == 0) {
		say("the DSP's last words (item %u): none\n", ITEM_CRASH_REASON);
		return;
	}
	bzero(text, sizeof(text));
	peek(at, text, LESSER(size, sizeof(text) - 1));
	say("the DSP's last words (item %u, %u bytes): \"%s\"\n", ITEM_CRASH_REASON, size, text);
}

/*
 * STAB3 (S-1, final survey 30 Nov), icedsp_fwatch (read only; default 1, 0 off): stabr, cam3t and gpb5 asked a DSP that
 * was already fatal (slave-kernel 0x107) to stop, and no line said when it went: the SHARED share (the kit's thread keeps
 * the DSP) has no fatal watch (svc_life's 100 ms check is the service's own life only). fwatch: the share's poll looks
 * every 100 ms and logs the fatal edge with its time and the SMEM last words; each run-end teardown step logs the word
 * after it. Bit 2 (icedsp_fwatch=3) also skips the stop ask of a DSP already fatal (pudding 0f98f0b5
 * drivers/board/adsp.c:1170-1177's pre-check: an entry not "up", or fatal, is not asked; the idea only, our own code).
 */
static uint32_t
dsp_fwatch(void)
{
	static int arg = -1;

	if (arg < 0) {
		uint32_t v = 1;

		(void)PE_parse_boot_argn("icedsp_fwatch", &v, sizeof(v));
		arg = (int)v;
	}
	return (uint32_t)arg;
}

/* the word now (after `step`, NULL: the 100 ms look, silent but for the edge); the fatal edge once, with the last words */
static void
dsp_fwatch_look(const char *step)
{
	static bool told;
	struct smp2p w;
	uint32_t s;

	if (dsp_fwatch() == 0 || smem == 0 || !their_words(&w)) {
		return;
	}
	s = slave_kernel(&w);
	if (step != NULL) {
		say("fwatch: %s: slave-kernel %#x at %llu ms\n", step, s, now_us() / 1000);
	}
	if ((s & DSP_FATAL) && !told) {
		told = true;
		iceaud_heal_mark_lost();	/* A3: the DSP-lost (fatal) edge */
		say("fwatch: THE DSP WENT FATAL by %llu ms (slave-kernel %#x)%s%s\n", now_us() / 1000, s, step ? ", after " : "",
		    step ? step : "");
		crash_reason();
		if (step == NULL) {
			hakios_iceland_llcc_island_look("the slice when the DSP went fatal");   /* DSP1 (thread context only) */
		}
	}
}

static void
dsp_fwatch_tick(void)
{
	static uint64_t next;

	if (now_us() >= next) {
		next = now_us() + 100000;
		dsp_fwatch_look(NULL);
	}
}

static void
ring(uint32_t client, uint32_t signal)
{
	wr(ipcc + IPCC_SEND_ID, client << 16 | signal);
}

/*
 * kit2 g-hw (D6): the ADSP's sleep-state handshake, with platform-sleep=1 only (platform-sleep-dsp=0 leaves it out).
 * Facts (GPL, written fresh): Reixo0/nx809j-mainline c590d1da patches 0321 (smp2p_sleepstate.c: bit 0 of the outbound
 * "sleepstate" entry set while the host is awake, cleared before a system suspend, set again after; the remote raises its
 * "sleepstate_see" entry to have the host wake and stay up 200 ms for what it held back) and 0322 (the entries on the ADSP
 * edge); the owner's DTS has the same (linux a2e1ea44d3c3 kaanapali-oneplus-iceland.dts:3936-3963, the inbound entry as
 * IRQ_TYPE_EDGE_BOTH). Sheng has no ADSP (its lid is a TLMM pin): no sheng reference for this. The wake itself is the
 * board's (iokit/Native/IcelandSleep/IcelandSleep.cpp): the IPCC line, hakios_iceland_adsp_see() below.
 */
static bool sleepstate_entry;           /* our item carries entry 1 "sleepstate" */

static bool
sleepstate_wanted(void)
{
	uint32_t ps = 0, dsp = 1;

	(void)PE_parse_boot_argn("platform-sleep-dsp", &dsp, sizeof(dsp));
	return PE_parse_boot_argn("platform-sleep", &ps, sizeof(ps)) && ps == 1 && dsp != 0;
}

/* the system's will-sleep (0) and has-powered-on (1): bit 0 of "sleepstate", the DSP rung; 0, or ENODEV (no entry) */
int hakios_iceland_adsp_sleepstate(int awake);
int
hakios_iceland_adsp_sleepstate(int awake)
{
	if (!sleepstate_entry || our_item == 0 || ipcc == 0) {
		return ENODEV;
	}
	poke(our_item + SMP2P_AT_VALUE(1), awake ? 1 : 0);
	ring(IPCC_CLIENT_LPASS, IPCC_SIGNAL_SMP2P);
	return 0;
}

/* the DSP's "sleepstate_see" entry as it is now, ~0u when it has none; any context (only reads of shared memory) */
uint32_t hakios_iceland_adsp_see(void);
uint32_t
hakios_iceland_adsp_see(void)
{
	char name[16];
	uint32_t valid;

	if (!sleepstate_entry || their_item == 0 || rd(smem + their_item) != SMP2P_MAGIC) {
		return ~0u;
	}
	valid = rd(smem + their_item + SMP2P_AT_COUNTS) >> 16;
	for (uint32_t i = 0; i < valid && i < 16; i++) {
		peek(their_item + SMP2P_AT_NAME(i), name, sizeof(name));
		if (strncmp(name, "sleepstate_see", sizeof(name)) == 0) {
			return rd(smem + their_item + SMP2P_AT_VALUE(i));
		}
	}
	return ~0u;
}

/* our item 429: made if missing (as Linux's smp2p probe), filled in: "master-kernel" = 0, version 1, restart acks */
static bool
our_item_ready(void)
{
	uint32_t size = 0, name[4] = { 0 };
	struct smp2p ours;

	our_item = find_item(ITEM_SMP2P_OURS, &size);
	if (our_item == 0) {
		if (!alloc_item(ITEM_SMP2P_OURS, (uint32_t)sizeof(struct smp2p))) {
			return false;
		}
		our_item = find_item(ITEM_SMP2P_OURS, &size);
		if (our_item == 0) {
			say("item %u is not found where it was just made\n", ITEM_SMP2P_OURS);
			return false;
		}
		say("our SMP2P item %u made at %#lx\n", ITEM_SMP2P_OURS, SMEM_PHYS + our_item);
	} else {
		say("our SMP2P item %u is there at %#lx: filled in again\n", ITEM_SMP2P_OURS, SMEM_PHYS + our_item);
	}
	for (uint32_t at = 0; at < sizeof(ours); at += 4) {
		poke(our_item + at, 0);
	}
	poke(our_item, SMP2P_MAGIC);
	poke(our_item + SMP2P_AT_HOSTS, HOST_APPS | HOST_ADSP << 16);
	strlcpy((char *)name, "master-kernel", sizeof(name));
	for (uint32_t w = 0; w < 4; w++) {
		poke(our_item + SMP2P_AT_NAME(0) + 4 * w, name[w]);
	}
	if (sleepstate_wanted()) {
		/* kit2 g-hw (D6): entry 1 "sleepstate", bit 0 set while the system is awake (as Linux's smp2p.c:519-531 adds an
		 * outbound entry: the name, then the valid count; kaanapali-oneplus-iceland.dts:3936-3963) */
		bzero(name, sizeof(name));
		strlcpy((char *)name, "sleepstate", sizeof(name));
		for (uint32_t w = 0; w < 4; w++) {
			poke(our_item + SMP2P_AT_NAME(1) + 4 * w, name[w]);
		}
		poke(our_item + SMP2P_AT_VALUE(1), 1);
		sleepstate_entry = true;
	}
	poke(our_item + SMP2P_AT_COUNTS, 16 | (sleepstate_entry ? 2u : 1u) << 16);
	poke(our_item + SMP2P_AT_VERSION, 1u << 8 | 1);        /* features: restart acks; version 1 */
	ring(IPCC_CLIENT_LPASS, IPCC_SIGNAL_SMP2P);
	peek(our_item, &ours, sizeof(ours));
	show_words("our item", &ours);
	return ours.magic == SMP2P_MAGIC;
}

static void
our_stop_bit(bool on)
{
	poke(our_item + SMP2P_AT_VALUE(0), on ? 1 : 0);
	ring(IPCC_CLIENT_LPASS, IPCC_SIGNAL_SMP2P);
}

/* ---- the always-on processor's mailbox (qcom_aoss.c) ------------------------------------------------------------ */

#define QMP_MAGIC_VALUE         0x4d41494c
#define QMP_UP                  0x0000ffffu
#define QMP_DOWN                0xffff0000u
#define QMP_THEIR_LINK          0x0c
#define QMP_THEIR_CHANNEL       0x14
#define QMP_OUR_LINK            0x24
#define QMP_OUR_LINK_ACK        0x28
#define QMP_OUR_CHANNEL         0x2c
#define QMP_OUR_CHANNEL_ACK     0x30
#define QMP_THEIR_LINK_ACK      0x10
#define QMP_THEIR_CHANNEL_ACK   0x18
#define QMP_OUR_BOX_SIZE        0x34
#define QMP_OUR_BOX             0x38
#define QMP_MSG_LEN             64

static uint32_t our_box;

static bool
qmp_wait(uint32_t offset, uint32_t value, uint32_t ms)
{
	for (uint32_t i = 0; i < ms; i++) {
		if (rd(aoss + offset) == value) {
			return true;
		}
		sleep_ms(1);
	}
	return rd(aoss + offset) == value;
}

static bool
qmp_open(void)
{
	uint32_t box = rd(aoss + QMP_OUR_BOX), size = rd(aoss + QMP_OUR_BOX_SIZE);

	if (rd(aoss) != QMP_MAGIC_VALUE || rd(aoss + 4) != 1 || size < QMP_MSG_LEN + 4 || box < 0x3c || box + size > 0x400 ||
	    (box & 3)) {
		say("AOSS mailbox: not one this knows (magic %#x, version %u, box %#x size %#x)\n", rd(aoss), rd(aoss + 4), box,
		    size);
		return false;
	}
	if (rd(aoss + QMP_OUR_LINK) == QMP_UP && rd(aoss + QMP_OUR_LINK_ACK) == QMP_UP && rd(aoss + QMP_OUR_CHANNEL) == QMP_UP &&
	    rd(aoss + QMP_THEIR_CHANNEL) == QMP_UP && rd(aoss + QMP_OUR_CHANNEL_ACK) == QMP_UP) {
		our_box = box;
		say("AOSS mailbox: open already\n");
		return true;
	}
	wr(aoss + QMP_THEIR_LINK_ACK, rd(aoss + QMP_THEIR_LINK));
	wr(aoss + QMP_OUR_LINK, QMP_UP);
	ring(IPCC_CLIENT_AOP, IPCC_SIGNAL_QMP);
	if (!qmp_wait(QMP_OUR_LINK_ACK, QMP_UP, 1000)) {
		say("AOSS mailbox: our link not acknowledged\n");
		wr(aoss + QMP_OUR_LINK, QMP_DOWN);
		ring(IPCC_CLIENT_AOP, IPCC_SIGNAL_QMP);
		return false;
	}
	wr(aoss + QMP_OUR_CHANNEL, QMP_UP);
	ring(IPCC_CLIENT_AOP, IPCC_SIGNAL_QMP);
	if (!qmp_wait(QMP_THEIR_CHANNEL, QMP_UP, 1000)) {
		say("AOSS mailbox: their channel does not open\n");
		wr(aoss + QMP_OUR_CHANNEL, QMP_DOWN);
		wr(aoss + QMP_OUR_LINK, QMP_DOWN);
		ring(IPCC_CLIENT_AOP, IPCC_SIGNAL_QMP);
		return false;
	}
	wr(aoss + QMP_THEIR_CHANNEL_ACK, QMP_UP);
	ring(IPCC_CLIENT_AOP, IPCC_SIGNAL_QMP);
	if (!qmp_wait(QMP_OUR_CHANNEL_ACK, QMP_UP, 1000)) {
		say("AOSS mailbox: our channel not acknowledged\n");
		return false;
	}
	our_box = box;
	say("AOSS mailbox: opened\n");
	return true;
}

static bool
qmp_send(const char *text)
{
	uint32_t words[QMP_MSG_LEN / 4] = { 0 };
	bool sent = false;

	lck_mtx_lock(&redwood_aop_mailbox_lock);
	if (our_box == 0 && !qmp_open()) {
		goto out;
	}
	strlcpy((char *)words, text, sizeof(words));
	if (rd(aoss + our_box) != 0) {
		say("AOSS mailbox still holds %u bytes: \"%s\" not sent\n", rd(aoss + our_box), text);
		goto out;
	}
	for (unsigned i = 0; i < QMP_MSG_LEN / 4; i++) {
		wr(aoss + our_box + 4 + 4 * i, words[i]);
	}
	wr(aoss + our_box, QMP_MSG_LEN);
	settle();
	ring(IPCC_CLIENT_AOP, IPCC_SIGNAL_QMP);
	sent = qmp_wait(our_box, 0, 1000);
	if (!sent) {
		wr(aoss + our_box, 0);
	}
	say("AOSS: \"%s\" %s\n", text, sent ? "taken" : "NOT TAKEN within a second");
out:
	lck_mtx_unlock(&redwood_aop_mailbox_lock);
	return sent;
}

/*
 * INST21P3 P3-9 (icegpu_acd, bsd/dev/hakios_iceland_gpu.c): one AOSS QMP text for the GPU's ACD request. The ADSP flow maps
 * the IPCC and AOSS blocks only in its own reads; this maps them here when it has not (the same two ml_io_map calls, the
 * same physical blocks), then sends through the mailbox the rest of this file uses (one lock, opened on first use).
 */
bool hakios_iceland_adsp_qmp(const char *text);
bool
hakios_iceland_adsp_qmp(const char *text)
{
	if (ipcc == 0) {
		ipcc = ml_io_map(IPCC_PHYS, 0x1000);
	}
	if (aoss == 0) {
		aoss = ml_io_map(AOSS_PHYS, 0x1000);
	}
	if (ipcc == 0 || aoss == 0) {
		return false;
	}
	return qmp_send(text);
}

/* ---- RPMh: the rails lcx / lmx (cmd-db, rpmh-rsc) ------------------------------------------------------------------- */

struct cmd_db_slave {
	uint16_t id, header_offset, data_offset, count, version, reserved[3];
};
struct cmd_db_entry {
	char id[8];
	uint32_t priority[2];
	uint32_t address;
	uint16_t length, offset;
};

/*
 * cmd-db lies outside the kernel's RAM window, so its "write-combined" mapping is Device memory (pmap's wimg_to_pte):
 * one byte at a time, never memcpy (its wide, unaligned loads fault there: the GPU kit's run ipad8)
 */
static void
cmd_db_copy(void *to, const uint8_t *from, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		((uint8_t *)to)[i] = ((const volatile uint8_t *)from)[i];
	}
}

/* address of a resource and (for a rail) its levels; *highest = the position of its highest level */
static uint32_t
cmd_db_lookup(const char *name, int *highest, char *levels, size_t levels_size)
{
	char id[8] = { 0 };
	const uint8_t *data;                    /* after version, magic, 8 slave headers (16 bytes each), checksum, reserved */

	if (!(cmd_db[4] == 0xdb && cmd_db[5] == 0x30 && cmd_db[6] == 0x03 && cmd_db[7] == 0x0c)) {
		return 0;
	}
	memcpy(id, name, LESSER(strlen(name), sizeof(id)));
	data = cmd_db + 8 + 8 * sizeof(struct cmd_db_slave) + 8;
	for (unsigned s = 0; s < 8; s++) {
		struct cmd_db_slave slave;

		cmd_db_copy(&slave, cmd_db + 8 + s * sizeof(slave), sizeof(slave));
		if (slave.id == 0 || slave.count > 512) {
			continue;
		}
		for (unsigned i = 0; i < slave.count; i++) {
			struct cmd_db_entry e;

			cmd_db_copy(&e, data + slave.header_offset + i * sizeof(e), sizeof(e));
			if (memcmp(e.id, id, sizeof(id)) != 0) {
				continue;
			}
			if (highest != NULL) {
				const uint8_t *lv = data + slave.data_offset + e.offset;
				int n = 0;

				*highest = -1;
				/* every level, as rpmhpd_update_level_mapping (RPMH_ARC_MAX_LEVELS 32; gfx.lvl has more than 16) */
				for (unsigned l = 0; l < e.length / 2u && l < 32; l++) {
					unsigned v = lv[2 * l] | lv[2 * l + 1] << 8;

					if (l > 0 && v == 0) {
						break;
					}
					*highest = (int)l;
					if (levels != NULL && n < (int)levels_size - 8) {
						n += snprintf(levels + n, levels_size - (size_t)n, " %u", v);
					}
				}
			}
			return e.address;
		}
	}
	return 0;
}

static struct {
	uint32_t wait, control, status, enable, cmd, stride;
} tcs = { 0x10, 0x14, 0x18, 0x1c, 0x30, 20 };
#define TCS(r)                  (rsc + TCS_BASE + (r))
#define TCS_IRQ_ENABLE          (rsc + TCS_BASE + 0x00)
#define TCS_IRQ_STATUS          (rsc + TCS_BASE + 0x04)
#define TCS_IRQ_CLEAR           (rsc + TCS_BASE + 0x08)
#define TCS_ACTIVE_MODE         (1u << 16)
#define TCS_TRIGGER             (1u << 24)
#define MSGID_WRITE_WAITED      (8u | 1u << 8 | 1u << 16)

static uint32_t lcx_addr, lmx_addr;
static int lcx_top, lmx_top;
static bool rails_held;

/* every use of TCS 0 (this file's and hakios_iceland_rpmh_vote's callers in other drivers) goes under this lock */
static LCK_GRP_DECLARE(rpmh_lck_grp, "iceland-rpmh");
static LCK_MTX_DECLARE(rpmh_lock, &rpmh_lck_grp);

static bool rpmh_write_n_locked(const uint32_t *a, const uint32_t *v, unsigned n);

/* n (1 or 2) commands through the active TCS 0, waited for (rpmh-rsc's __tcs_buffer_write + __tcs_set_trigger) */
static bool
rpmh_write_n(const uint32_t *a, const uint32_t *v, unsigned n)
{
	bool done;

	lck_mtx_lock(&rpmh_lock);
	done = rpmh_write_n_locked(a, v, n);
	lck_mtx_unlock(&rpmh_lock);
	return done;
}

/*
 * INST18WA Q7, boot-arg icerpmh_irqarm=1 (code default 0: the write is as it was). Method: OnePlus Pad 2 Pro 1b73fee
 * "require a fresh completion IRQ for GPU RPMh writes" (BSD-2-Clause-Patent; written here) with Linux rpmh-rsc (this tablet's
 * tree, drivers/soc/qcom/rpmh-rsc.c, enable_tcs_irq :417-428 and tcs_write :678-691, GPL, facts only): the completion bit of the
 * TCS in use is armed in RSC_DRV_IRQ_ENABLE (a read-modify-write of that one bit) before the trigger, the stale-status check
 * is made after the clear (a completion bit that stays set after RSC_DRV_IRQ_CLEAR is not ours: nothing is sent, the TCS
 * is left alone), and on every exit only that bit of IRQ_ENABLE is put back as it was found (a bit another consumer of the
 * DRV owns is never touched). The existing fresh wait on IRQ_STATUS (cf2a39e) is kept as it is, not duplicated.
 * Values: IRQ_ENABLE / IRQ_STATUS / IRQ_CLEAR at TCS_BASE + 0x00 / 0x04 / 0x08 (rpmh-rsc.c:162-164, the driver's own TCS_IRQ_*;
 * TCS_BASE 0xd00 and RSC_PHYS from this file), bit 0 = TCS 0, the only TCS this path uses. Line "icerpmh_irqarm: <0|1> writes N armed N
 * stale_refused N restored N" on the first write and at 1, 2, 4... armed writes.
 */
static int irqarm_word = -1;
static uint32_t irqarm_writes, irqarm_armed, irqarm_stale, irqarm_restored, irqarm_next = 1;

static bool
irqarm_on(void)
{
	if (irqarm_word < 0) {
		uint32_t w = 0;

		(void)PE_parse_boot_argn("icerpmh_irqarm", &w, sizeof(w));
		irqarm_word = w == 1;
		printf("icerpmh_irqarm: %d writes 0 armed 0 stale_refused 0 restored 0 (%s)\n", irqarm_word,
		    irqarm_word ? "TCS 0 completion IRQ armed before the trigger, only its bit restored (Q7)" : "as before");
	}
	return irqarm_word != 0;
}

static bool
rpmh_write_n_locked(const uint32_t *a, const uint32_t *v, unsigned n)
{
	uint64_t began;
	uint32_t done = 0, mask = (1u << n) - 1, en_old = 0;
	const bool arm = irqarm_on();

	if (rd(TCS(tcs.status)) == 0) {
		say("RPMh TCS 0 busy (control %#x): not asked\n", rd(TCS(tcs.control)));
		return false;
	}
	wr(TCS_IRQ_CLEAR, 1);
	if (arm) {
		irqarm_writes++;
		if (rd(TCS_IRQ_STATUS) & 1) {
			irqarm_stale++;
			say("RPMh TCS 0: a completion bit stays set after the clear (status %#x): not asked (icerpmh_irqarm, %u times)\n",
			    rd(TCS_IRQ_STATUS), irqarm_stale);
			printf("icerpmh_irqarm: 1 writes %u armed %u stale_refused %u restored %u\n", irqarm_writes, irqarm_armed,
			    irqarm_stale, irqarm_restored);
			return false;
		}
		en_old = rd(TCS_IRQ_ENABLE);
		wr(TCS_IRQ_ENABLE, en_old | 1u);
		irqarm_armed++;
	}
	for (unsigned i = 0; i < n; i++) {
		wr(TCS(tcs.cmd + i * tcs.stride), MSGID_WRITE_WAITED);
		wr(TCS(tcs.cmd + i * tcs.stride + 4), a[i]);
		wr(TCS(tcs.cmd + i * tcs.stride + 8), v[i]);
	}
	wr(TCS(tcs.wait), mask);
	wr(TCS(tcs.enable), mask);
	settle();
	wr(TCS(tcs.control), rd(TCS(tcs.control)) & ~TCS_TRIGGER);
	wr(TCS(tcs.control), rd(TCS(tcs.control)) | TCS_ACTIVE_MODE);
	wr(TCS(tcs.control), rd(TCS(tcs.control)) | TCS_TRIGGER);
	for (began = now_us(); now_us() - began < 100000;) {
		if ((done = rd(TCS_IRQ_STATUS) & 1) != 0) {
			break;
		}
		delay_for_interval(50, NSEC_PER_USEC);
	}
	wr(TCS_IRQ_CLEAR, 1);
	wr(TCS(tcs.control), rd(TCS(tcs.control)) & ~(TCS_TRIGGER | TCS_ACTIVE_MODE));
	wr(TCS(tcs.enable), 0);
	if (arm) {
		wr(TCS_IRQ_ENABLE, (rd(TCS_IRQ_ENABLE) & ~1u) | (en_old & 1u));  /* only TCS 0's bit, as it was found */
		irqarm_restored++;
		if (irqarm_armed >= irqarm_next) {
			irqarm_next = irqarm_armed * 2;
			printf("icerpmh_irqarm: 1 writes %u armed %u stale_refused %u restored %u\n", irqarm_writes, irqarm_armed,
			    irqarm_stale, irqarm_restored);
		}
	}
	return done != 0;
}

/*
 * ---- Exported RPMh regulator votes (for other iceland drivers, e.g. the WCN7860's power: kit 23c) ------------------
 *   int hakios_iceland_rpmh_vote(const char *name, int32_t mode, uint32_t uv, bool enable);
 *   int hakios_iceland_rpmh_release(const char *name);
 * name = the cmd-db resource as rpmh-regulator builds it ("L15B_E0", "B1B_E0", "L2G_E0", "S1J_E1", ...: "%c%d%s"
 * type letter, index, pmic-id for "_E" pmic-ids). As rpmh-regulator's requests, each one command, waited for, through
 * the apps RSC's TCS 0 under rpmh_lock: mode >= 0 -> MODE (+8) = mode (the raw PMIC mode value rpmh-regulator sends:
 * nldo530 LPM 4 / OPM 5 / HPM 7, BOB PFM 4 / AUTO 6 / PWM 7, SMPS ...), uv != 0 -> VOLTAGE (+0) = uv in mV (rounded
 * up), then ENABLE (+4) = enable. release = ENABLE 0 only (this DRV's vote off; RPMh keeps the other DRVs' votes --
 * but a vote the boot chain made on the apps DRV for the same resource goes too: callers decide). Every command is
 * logged ("icedsp: RPMh vote: ..."). Returns 0, -1 (not in cmd-db: nothing sent), -2 (a command not done). Works
 * before or without icedsp: the RSC and cmd-db are mapped on first use.
 */
/* SLP0 Phase 0 survey state (read only): run once, at the first successful rpmh_ensure (below, under rpmh_lock as
 * every caller holds it); the per-resource aux log below is first-per-name. Defined with bcm_aux2 further down. */
static bool slp0_survey_done;
static void slp0_survey_locked(void);

static bool
rpmh_ensure(void)
{
	if (rsc == 0) {
		vm_offset_t r = ml_io_map(RSC_PHYS, 0x10000);

		if (r == 0) {
			return false;
		}
		if ((rd(r) >> 16 & 0xff) >= 3) {
			tcs.wait = 0x20; tcs.control = 0x24; tcs.status = 0x28; tcs.enable = 0x2c; tcs.cmd = 0x34; tcs.stride = 24;
		}
		rsc = r;
	}
	if (cmd_db == NULL) {
		cmd_db = (const uint8_t *)ml_io_map_unmappable(CMD_DB_PHYS, CMD_DB_SIZE, VM_WIMG_WCOMB);
	}
	if (cmd_db != NULL && !slp0_survey_done) {
		slp0_survey_done = true;        /* once: the boot-chain image, before this DRV's first vote below */
		slp0_survey_locked();
	}
	return cmd_db != NULL;
}

int hakios_iceland_rpmh_vote(const char *name, int32_t mode, uint32_t uv, bool enable);
int hakios_iceland_rpmh_release(const char *name);

int
hakios_iceland_rpmh_vote(const char *name, int32_t mode, uint32_t uv, bool enable)
{
	uint32_t addr, a, v;
	bool ok = true;

	lck_mtx_lock(&rpmh_lock);
	if (!rpmh_ensure() || (addr = cmd_db_lookup(name, NULL, NULL, 0)) == 0) {
		lck_mtx_unlock(&rpmh_lock);
		say("RPMh vote: %s not in cmd-db (or no RSC): nothing sent\n", name);
		return -1;
	}
	if (mode >= 0) {
		a = addr + 8;
		v = (uint32_t)mode;
		ok &= rpmh_write_n_locked(&a, &v, 1);
		say("RPMh vote: %s MODE (%#x) = %u: %s\n", name, a, v, ok ? "done" : "NOT DONE");
	}
	if (ok && uv != 0) {
		a = addr;
		v = (uv + 999) / 1000;
		ok &= rpmh_write_n_locked(&a, &v, 1);
		say("RPMh vote: %s VOLTAGE (%#x) = %u mV: %s\n", name, a, v, ok ? "done" : "NOT DONE");
	}
	if (ok) {
		a = addr + 4;
		v = enable ? 1 : 0;
		ok &= rpmh_write_n_locked(&a, &v, 1);
		say("RPMh vote: %s ENABLE (%#x) = %u: %s\n", name, a, v, ok ? "done" : "NOT DONE");
	}
	lck_mtx_unlock(&rpmh_lock);
	return ok ? 0 : -2;
}

int
hakios_iceland_rpmh_release(const char *name)
{
	return hakios_iceland_rpmh_vote(name, -1, 0, false);
}

/* a resource's cmd-db address (0 = not there, or no cmd-db); reads only: for a driver's survey before it votes */
uint32_t hakios_iceland_rpmh_addr(const char *name);

uint32_t
hakios_iceland_rpmh_addr(const char *name)
{
	uint32_t addr;

	lck_mtx_lock(&rpmh_lock);
	addr = rpmh_ensure() ? cmd_db_lookup(name, NULL, NULL, 0) : 0;
	lck_mtx_unlock(&rpmh_lock);
	return addr;
}

/*
 * scan45 (kit 34ux2, icewifi_uv=1 in the harvest driver): the same commands in the order Linux's regulator core and
 * rpmh-regulator send them for a consumer's rail (set_machine_constraints: voltage, then the initial mode; the enable
 * last) and UniXNU's WifiProbe sends them: VOLTAGE (+0) = mv (when mv != 0), MODE (+8) = mode (when mode >= 0), then
 * ENABLE (+4) = enable (when enable >= 0). Each one command, waited for, logged as hakios_iceland_rpmh_vote's. mv is
 * in mV as sent (no rounding here). A voltage-only command (34ux2's release) is hakios_iceland_rpmh_volt(name, mv)
 * below. Returns 0, -1 (not in cmd-db: nothing sent), -2 (a command not done).
 */
int hakios_iceland_rpmh_vote_vme(const char *name, uint32_t mv, int32_t mode, int enable);
int hakios_iceland_rpmh_volt(const char *name, uint32_t mv);

int
hakios_iceland_rpmh_vote_vme(const char *name, uint32_t mv, int32_t mode, int enable)
{
	uint32_t addr, a, v;
	bool ok = true;

	lck_mtx_lock(&rpmh_lock);
	if (!rpmh_ensure() || (addr = cmd_db_lookup(name, NULL, NULL, 0)) == 0) {
		lck_mtx_unlock(&rpmh_lock);
		say("RPMh vote: %s not in cmd-db (or no RSC): nothing sent\n", name);
		return -1;
	}
	if (mv != 0) {
		a = addr;
		v = mv;
		ok &= rpmh_write_n_locked(&a, &v, 1);
		say("RPMh vote: %s VOLTAGE (%#x) = %u mV: %s (scan45 order: voltage, mode, enable)\n", name, a, v,
		    ok ? "done" : "NOT DONE");
	}
	if (ok && mode >= 0) {
		a = addr + 8;
		v = (uint32_t)mode;
		ok &= rpmh_write_n_locked(&a, &v, 1);
		say("RPMh vote: %s MODE (%#x) = %u: %s\n", name, a, v, ok ? "done" : "NOT DONE");
	}
	if (ok && enable >= 0) {
		a = addr + 4;
		v = enable ? 1 : 0;
		ok &= rpmh_write_n_locked(&a, &v, 1);
		say("RPMh vote: %s ENABLE (%#x) = %u: %s\n", name, a, v, ok ? "done" : "NOT DONE");
	}
	lck_mtx_unlock(&rpmh_lock);
	return ok ? 0 : -2;
}

/* one VOLTAGE command only (mv may be 0: this DRV's voltage request taken back), nothing else */
int
hakios_iceland_rpmh_volt(const char *name, uint32_t mv)
{
	uint32_t addr, a, v;
	bool ok;

	lck_mtx_lock(&rpmh_lock);
	if (!rpmh_ensure() || (addr = cmd_db_lookup(name, NULL, NULL, 0)) == 0) {
		lck_mtx_unlock(&rpmh_lock);
		say("RPMh vote: %s not in cmd-db (or no RSC): nothing sent\n", name);
		return -1;
	}
	a = addr;
	v = mv;
	ok = rpmh_write_n_locked(&a, &v, 1);
	lck_mtx_unlock(&rpmh_lock);
	say("RPMh vote: %s VOLTAGE (%#x) = %u mV (voltage only): %s\n", name, a, v, ok ? "done" : "NOT DONE");
	return ok ? 0 : -2;
}

static bool
rpmh_write2(uint32_t a0, uint32_t v0, uint32_t a1, uint32_t v1)
{
	const uint32_t a[2] = { a0, a1 }, v[2] = { v0, v1 };

	return rpmh_write_n(a, v, 2);
}

/*
 * The crypto engine's bus clock (BCM "CE0", the only one on MASTER_CRYPTO's path that is not keep-alive: kaanapali.c
 * icc-rpmh, qxm_crypto). Linux's qcom_scm votes the path MASTER_CRYPTO -> SLAVE_EBI1 (the scm node's interconnects)
 * at peak UINT_MAX around every PAS call (qcom_scm_bw_enable/disable): TrustZone hashes and checks the images with the
 * crypto engine, and without the vote its clock may be off -- a PAS call that never comes back. The command is
 * bcm-voter's tcs_cmd_gen: commit (bit 30), valid (bit 29), vote_x (avg) 0, vote_y (peak) clipped to 0x3fff.
 */
#define BCM_COMMIT              (1u << 30)
#define BCM_VALID               (1u << 29)
#define BCM_VOTE_MAX            0x3fffu
static uint32_t ce0_addr, lp0_addr;
static bool ce_held, lp0_held;

/* one BCM at peak (up) or no vote (down), as tcs_cmd_gen; *held follows what RPMh took */
static bool
bcm_vote(const char *name, const char *what, uint32_t addr, bool up, bool *held)
{
	uint32_t v = up ? BCM_COMMIT | BCM_VALID | BCM_VOTE_MAX : BCM_COMMIT;
	bool done;

	if (!up && !*held) {
		return true;
	}
	if (addr == 0) {
		say("cmd-db has no %s: no %s vote\n", name, what);
		return false;
	}
	done = rpmh_write_n(&addr, &v, 1);
	say("RPMh: %s (%#x) = %#x (%s %s): %s\n", name, addr, v, what, up ? "on" : "released", done ? "done" : "NOT DONE");
	*held = up && done;
	return done;
}

static bool
crypto_vote(bool up)
{
	return bcm_vote("CE0", "crypto engine bus", ce0_addr, up, &ce_held);
}

/*
 * The DSP's own path to DDR: qcom_q6v5_prepare() sets the remoteproc node's interconnects (MASTER_LPASS_PROC ->
 * SLAVE_EBI1, TAG_ALWAYS) to peak UINT_MAX before "load_state on", and qcom_q6v5_handover_interrupt() /
 * qcom_q6v5_unprepare() set it back to 0. On that path (kaanapali.c: qnm_lpinoc_dsp_qns4m .. qns_lpi_aon_noc ..
 * qnm_lpass_lpinoc / qns_lpass_aggnoc .. gem noc .. llcc .. ebi) BCM "LP0" is the only one that is not keep-alive,
 * apart from ACV (DDR's one-hot "active" mask): SH0 and MC0 are keep-alive and already voted by the boot chain for
 * the display, and are left alone, as is ACV (a release would take the boot chain's vote away too). data-a-live
 * (same SoC, patch 0228): without this vote the DSP never says ready.
 */
static bool
lpass_bus_vote(bool up)
{
	return bcm_vote("LP0", "LPASS bus to DDR", lp0_addr, up, &lp0_held);
}

/*
 * Exported for other iceland drivers (the WCN7860 kit 23e2i: BCM "SN4", PCIe0 -> DDR): one BCM by its cmd-db name, at
 * peak max (up) or no vote (down), the same command as CE0 / LP0 above. 0 done, -1 not in cmd-db, -2 not done.
 */
int hakios_iceland_rpmh_bcm(const char *name, bool up);

int
hakios_iceland_rpmh_bcm(const char *name, bool up)
{
	uint32_t addr = 0;
	bool held = !up, done;

	lck_mtx_lock(&rpmh_lock);
	if (rpmh_ensure()) {
		addr = cmd_db_lookup(name, NULL, NULL, 0);
	}
	lck_mtx_unlock(&rpmh_lock);
	if (addr == 0) {
		say("RPMh BCM: %s not in cmd-db (or no RSC): nothing sent\n", name);
		return -1;
	}
	done = bcm_vote(name, "exported BCM", addr, up, &held);
	return done ? 0 : -2;
}

/*
 * 20y (hakios_iceland_cpu.c, icecpu_ddr): one BCM by its cmd-db name, a whole BCM_TCS_CMD word as the caller made it
 * (commit, valid, AB, IB). It replaces this RSC's earlier vote on that BCM. 0 done, -1 not in cmd-db, -2 not done.
 */
int hakios_iceland_rpmh_bcm_cmd(const char *name, uint32_t cmd);

/*
 * S15 Y4 (14 Dec 2026), boot-arg icesleep_cx (IcelandSleep.cpp; code default 0, see there): the BCM votes this kernel itself holds, withdrawn
 * for the sleep and sent again at the wake. Method: yzddmr6 10050313 local patches "withdraw non-keepalive BCMs on sleep" and "withdraw boot chain
 * and unused HLOS BCMs" (APSL-2.0; method only), which in turn follow Linux bcm-voter.c (a BCM with no vote left is sent as commit with valid
 * clear). Adaptation: yz fills the APPS DRV2 sleep / wake TCSes from a sleep cache; ours has no sleep-set transport (rpmh_write_n is the active
 * TCS only), so the withdrawal is done on the active set, from thread context (sleepWake WillSleep / HasPoweredOn), over the BCMs hakios_iceland_
 * rpmh_bcm_cmd sent (SH0 / MC0 from icecpu_ddr and DPU bandwidth, at most four names), and their last commands are kept here. The boot chain's own
 * votes stay (we never replaced them: nothing recorded), the AOP then sees no DDR / SHUB request from the AP while it sleeps.
 */
#define CX_REC_MAX      4
static struct {
	char name[8];
	uint32_t cmd;
} cx_rec[CX_REC_MAX];
static unsigned cx_rec_n, cx_out_n;
static bool cx_withdrawn;

int
hakios_iceland_rpmh_bcm_cmd(const char *name, uint32_t cmd)
{
	uint32_t addr = 0;
	bool done;

	lck_mtx_lock(&rpmh_lock);
	if (rpmh_ensure()) {
		addr = cmd_db_lookup(name, NULL, NULL, 0);
	}
	if (addr != 0) {
		unsigned i;

		for (i = 0; i < cx_rec_n && strncmp(cx_rec[i].name, name, sizeof(cx_rec[i].name)) != 0; i++) {
		}
		if (i < CX_REC_MAX) {
			if (i == cx_rec_n) {
				strlcpy(cx_rec[i].name, name, sizeof(cx_rec[i].name));
				cx_rec_n++;
			}
			cx_rec[i].cmd = cmd;
		}
	}
	lck_mtx_unlock(&rpmh_lock);
	if (addr == 0) {
		return -1;
	}
	done = rpmh_write_n(&addr, &cmd, 1);
	return done ? 0 : -2;
}

/* S15 Y4: withdraw (out = true) or send again the recorded BCM votes; returns the number of BCMs done, *failed those that were not */
unsigned hakios_iceland_rpmh_cx_votes(bool out, unsigned *failed);

unsigned
hakios_iceland_rpmh_cx_votes(bool out, unsigned *failed)
{
	char name[CX_REC_MAX][8];
	uint32_t cmd[CX_REC_MAX];
	unsigned n, done = 0, bad = 0;

	lck_mtx_lock(&rpmh_lock);
	if (out == cx_withdrawn) {
		lck_mtx_unlock(&rpmh_lock);
		*failed = 0;
		return 0;
	}
	cx_withdrawn = out;
	n = cx_rec_n;
	for (unsigned i = 0; i < n; i++) {
		memcpy(name[i], cx_rec[i].name, sizeof(name[i]));
		cmd[i] = out ? BCM_COMMIT : cx_rec[i].cmd;      /* commit, valid clear, no vote: Linux bcm-voter.c's "no vote" */
	}
	lck_mtx_unlock(&rpmh_lock);
	for (unsigned i = 0; i < n; i++) {
		uint32_t addr;

		lck_mtx_lock(&rpmh_lock);
		addr = rpmh_ensure() ? cmd_db_lookup(name[i], NULL, NULL, 0) : 0;
		lck_mtx_unlock(&rpmh_lock);
		if (addr != 0 && rpmh_write_n(&addr, &cmd[i], 1)) {
			done++;
		} else {
			bad++;
		}
	}
	cx_out_n = out ? done : 0;
	*failed = bad;
	return done;
}

/*
 * DISP3 kit 6 (icedpo_bw, hakios_iceland_dpu.c): a BCM's cmd-db aux data (cmd_db_read_aux_data, struct bcm_db: le32 unit,
 * le16 width, u8 vcd), read only, so its vote is made in its own units. 0 done, -1 not in cmd-db (or no aux data).
 *
 * SLP0 Phase 0 (12 Dec, sleepdesign): the walk is factored into bcm_aux_locked (rpmh_lock HELD, rpmh_ensure done;
 * returns 0 found+full aux, 1 found+short aux, -1 absent), which also returns the entry address and aux byte 6 --
 * the VCD id the old helper dropped (aux[6] was copied into its buffer and discarded). Public behaviour is
 * unchanged (0 only with a full 8-byte aux; *unit/*width set only then); hakios_iceland_rpmh_bcm_aux2 is the same
 * read with *vcd returned. The wrappers add one "slp0:" line for the first successful call per resource name
 * (packed first-4-bytes key, 16 names tracked; every BCM name voted from here is <= 4 chars), logged after
 * unlocking, so steady state costs nothing.
 */
static uint32_t slp0_aux_seen[16];
static unsigned slp0_aux_seen_n;

static bool
slp0_aux_first(const char *name)
{
	uint32_t key = 0;

	for (unsigned i = 0; i < 4 && name[i] != '\0'; i++) {
		key |= (uint32_t)(uint8_t)name[i] << (8 * i);
	}
	for (unsigned i = 0; i < slp0_aux_seen_n; i++) {
		if (slp0_aux_seen[i] == key) {
			return false;
		}
	}
	if (slp0_aux_seen_n < 16) {
		slp0_aux_seen[slp0_aux_seen_n++] = key;
	}
	return true;
}

static int
bcm_aux_locked(const char *name, uint32_t *addr, uint32_t *unit, uint32_t *width, uint32_t *vcd)
{
	char id[8] = { 0 };
	int r = -1;

	if (cmd_db == NULL || !(cmd_db[4] == 0xdb && cmd_db[5] == 0x30 && cmd_db[6] == 0x03 && cmd_db[7] == 0x0c)) {
		return -1;
	}
	memcpy(id, name, LESSER(strlen(name), sizeof(id)));
	{
		const uint8_t *data = cmd_db + 8 + 8 * sizeof(struct cmd_db_slave) + 8;

		for (unsigned s = 0; s < 8 && r < 0; s++) {
			struct cmd_db_slave slave;

			cmd_db_copy(&slave, cmd_db + 8 + s * sizeof(slave), sizeof(slave));
			if (slave.id == 0 || slave.count > 512) {
				continue;
			}
			for (unsigned i = 0; i < slave.count; i++) {
				struct cmd_db_entry e;

				cmd_db_copy(&e, data + slave.header_offset + i * sizeof(e), sizeof(e));
				if (memcmp(e.id, id, sizeof(id)) != 0) {
					continue;
				}
				if (addr != NULL) {
					*addr = e.address;
				}
				r = 1;
				if (e.length >= 8) {
					uint8_t aux[8];

					cmd_db_copy(aux, data + slave.data_offset + e.offset, sizeof(aux));
					if (unit != NULL) {
						*unit = aux[0] | aux[1] << 8 | aux[2] << 16 | (uint32_t)aux[3] << 24;
					}
					if (width != NULL) {
						*width = aux[4] | aux[5] << 8;
					}
					if (vcd != NULL) {
						*vcd = aux[6];
					}
					r = 0;
				}
				break;
			}
		}
	}
	return r;
}

static int
bcm_aux_common(const char *name, uint32_t *unit, uint32_t *width, uint32_t *vcd, const char *via)
{
	uint32_t addr = 0, u = 0, w = 0, v = 0;
	int lr, r = -1;

	lck_mtx_lock(&rpmh_lock);
	lr = rpmh_ensure() ? bcm_aux_locked(name, &addr, &u, &w, &v) : -1;
	lck_mtx_unlock(&rpmh_lock);
	if (lr == 0) {
		if (unit != NULL) {
			*unit = u;
		}
		if (width != NULL) {
			*width = w;
		}
		if (vcd != NULL) {
			*vcd = v;
		}
		r = 0;
		if (slp0_aux_first(name)) {
			slp0say("aux %s addr %#x unit %u width %u vcd %u (%s)\n", name, addr, u, w, v, via);
		}
	}
	return r;
}

int hakios_iceland_rpmh_bcm_aux(const char *name, uint32_t *unit, uint32_t *width);

int
hakios_iceland_rpmh_bcm_aux(const char *name, uint32_t *unit, uint32_t *width)
{
	return bcm_aux_common(name, unit, width, NULL, "bcm_aux");
}

/* SLP0: as bcm_aux, plus the VCD id (cmd-db aux byte 6) in *vcd (NULL allowed for either output) */
int hakios_iceland_rpmh_bcm_aux2(const char *name, uint32_t *unit, uint32_t *width, uint32_t *vcd);

int
hakios_iceland_rpmh_bcm_aux2(const char *name, uint32_t *unit, uint32_t *width, uint32_t *vcd)
{
	return bcm_aux_common(name, unit, width, vcd, "bcm_aux2");
}

/*
 * SLP0 Phase 0 survey (read only, once, from rpmh_ensure with rpmh_lock held): the cmd-db VCD map for the BCMs the
 * #10 aggregator design names, the ACV contradiction stated with provenance, and the drv-2 TCS slot contents
 * (TCS3-4 sleep, TCS5-6 wake, plus TCS0-2 as found). Safety reasoning: every access is a plain 32-bit read (rd())
 * of config / status / command words -- nothing is written, no WAIT/ENABLE is programmed, no trigger is set and
 * IRQ_CLEAR is never touched, so a staged sleep/wake command cannot fire from being read and no completion is
 * consumed; this DRV has only ever written TCS0, so TCS3-6 here are the boot chain's image, read at the first
 * APPS vote of the boot (built-in governor votes, seconds in; since P123-90, iceufs_startwait=0, the PCIe start's supply
 * votes can come first, so the survey can run inside the PCIe start). On QEMU's virt nothing is read (psci_smp_hvc).
 * Register facts are owner's Linux rpmh-rsc.c field layout only (GPL, nothing copied): DRV_PRNT_CHLD_CONFIG at
 * +0x0c (ncpt bits 31:27, max_tcs for drv-2 bits 17:12), TCS stride 672 from the DT tcs-offset 0xd00. The per-TCS
 * offsets are this file's own tcs.* (v2/v3 chosen in rpmh_ensure); cmd STATUS/RESP sit at +0x0c/+0x10 from
 * tcs.cmd in both layouts. Nonzero slots only are listed; an all-zero set is said in its TCS line.
 */
static void
slp0_survey_locked(void)
{
	static const char *const names[] = { "MM0", "MM1", "SH0", "SH1", "MC0", "ACV", "CN0", "CE0", "LP0", "SN4" };
	uint32_t id, cfg, ncpt, max_tcs, slots;

	if (psci_smp_hvc != 0) {
		slp0say("survey: QEMU (psci hvc): no RSC/cmd-db read, skipped\n");
		return;
	}
	id = rd(rsc);
	cfg = rd(rsc + 0x0c);
	ncpt = cfg >> 27 & 0x1f;
	max_tcs = cfg >> 12 & 0x3f;
	slp0say("tcs-cfg drv-2 id %#x (v%u.%u) prnt-chld %#x ncpt %u max_tcs %u; tcs-offset 0xd00 stride 672; dt sets: active TCS0-2, sleep TCS3-4, wake TCS5-6\n",
	    id, id >> 16 & 0xff, id >> 8 & 0xff, cfg, ncpt, max_tcs);
	for (unsigned i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		uint32_t addr = 0, unit = 0, width = 0, vcd = 0;
		int lr = bcm_aux_locked(names[i], &addr, &unit, &width, &vcd);

		if (lr == 0) {
			slp0say("vcd %s addr %#x unit %u width %u vcd %u (survey)\n", names[i], addr, unit, width, vcd);
		} else if (lr == 1) {
			slp0say("vcd %s addr %#x aux SHORT: unit/width/vcd unread (survey)\n", names[i], addr);
		} else {
			slp0say("vcd %s NOT in cmd-db (survey)\n", names[i]);
		}
	}
	slp0say("acv-claim: owner-Linux icc kaanapali.c ACV enable_mask BIT(3) (vote_y 8), not in this tree; in-tree APPS ACV voter: none (this file leaves ACV alone); the GMU table's ACV word is the acv-gmu line (hakios_iceland_gpu.c) -- BIT(3) vs bit 2 is to be resolved from those device lines, no aggregator here\n");
	slots = ncpt;
	if (slots == 0 || slots > 16) {
		slots = 16;                     /* the reserved command space is 16 slots per TCS */
	}
	for (unsigned t = 0; t < 7; t++) {
		struct {
			uint32_t msgid, addr, data, cstat, resp;
		} sg[16];
		const vm_offset_t base = rsc + TCS_BASE + t * 672;
		const char *kind = t < 3 ? "active" : t < 5 ? "sleep" : "wake";
		unsigned nz = 0;

		for (unsigned i = 0; i < slots; i++) {
			const vm_offset_t c = base + tcs.cmd + i * tcs.stride;

			sg[i].msgid = rd(c);
			sg[i].addr = rd(c + 4);
			sg[i].data = rd(c + 8);
			sg[i].cstat = rd(c + 0x0c);
			sg[i].resp = rd(c + 0x10);
			if (sg[i].msgid != 0 || sg[i].addr != 0 || sg[i].data != 0) {
				nz++;
			}
		}
		slp0say("tcs%u %s status %#x control %#x enable %#x wait %#x slots %u nonzero %u\n", t, kind,
		    rd(base + tcs.status), rd(base + tcs.control), rd(base + tcs.enable), rd(base + tcs.wait), slots, nz);
		for (unsigned i = 0; i < slots; i++) {
			if (sg[i].msgid != 0 || sg[i].addr != 0 || sg[i].data != 0) {
				slp0say("tcs%u slot%u msgid %#x addr %#x data %#x cmdstat %#x resp %#x\n", t, i, sg[i].msgid,
				    sg[i].addr, sg[i].data, sg[i].cstat, sg[i].resp);
			}
		}
	}
}

/*
 * 46cn4b G6 (the Wi-Fi omnibus, owner's yes 7 Nov): an ARC rail (e.g. "lmx.lvl") voted to the first level of its
 * cmd-db table that is >= vlvl (rpmhpd's mapping of a corner value to a level index). Returns the level index sent,
 * -1 not in cmd-db / no table, -2 not done. Never released here (RPMh takes the highest vote over all voters).
 */
int hakios_iceland_rpmh_arc(const char *name, uint32_t vlvl);

int
hakios_iceland_rpmh_arc(const char *name, uint32_t vlvl)
{
	char levels[256];
	int highest = -1, idx = -1, n = 0;
	uint32_t addr = 0, v, val[32];
	bool done;

	lck_mtx_lock(&rpmh_lock);
	if (rpmh_ensure()) {
		addr = cmd_db_lookup(name, &highest, levels, sizeof(levels));
	}
	if (addr == 0 || highest < 0) {
		lck_mtx_unlock(&rpmh_lock);
		say("RPMh ARC: %s not in cmd-db (or no level table): nothing sent\n", name);
		return -1;
	}
	/* the table as text " v0 v1 ..." (cmd_db_lookup's form) back into numbers */
	for (const char *p = levels; *p && n < 32;) {
		while (*p == ' ') {
			p++;
		}
		if (*p < '0' || *p > '9') {
			break;
		}
		v = 0;
		while (*p >= '0' && *p <= '9') {
			v = v * 10 + (uint32_t)(*p++ - '0');
		}
		val[n++] = v;
	}
	for (int i = 0; i < n; i++) {
		if (val[i] >= vlvl) {
			idx = i;
			break;
		}
	}
	if (idx < 0) {
		lck_mtx_unlock(&rpmh_lock);
		say("RPMh ARC: %s levels%s: none >= %u: nothing sent\n", name, levels, vlvl);
		return -1;
	}
	v = (uint32_t)idx;
	done = rpmh_write_n_locked(&addr, &v, 1);
	lck_mtx_unlock(&rpmh_lock);
	say("RPMh ARC: %s (%#x) levels%s: level index %d (value %u, asked %u) sent: %s\n", name, addr, levels, idx, val[idx],
	    vlvl, done ? "done" : "NOT DONE");
	return done ? idx : -2;
}

/*
 * S16 K2 GN-10: the withdrawal of hakios_iceland_rpmh_arc's vote: level index 0 (off) for the application processor's own request
 * (RPMh takes the highest over all voters, the GMU's among them). 0 done, -1 not in cmd-db, -2 not done.
 */
int hakios_iceland_rpmh_arc_off(const char *name);

int
hakios_iceland_rpmh_arc_off(const char *name)
{
	char levels[256];
	int highest = -1;
	uint32_t addr = 0, v = 0;
	bool done;

	lck_mtx_lock(&rpmh_lock);
	if (rpmh_ensure()) {
		addr = cmd_db_lookup(name, &highest, levels, sizeof(levels));
	}
	if (addr == 0 || highest < 0) {
		lck_mtx_unlock(&rpmh_lock);
		return -1;
	}
	done = rpmh_write_n_locked(&addr, &v, 1);
	lck_mtx_unlock(&rpmh_lock);
	return done ? 0 : -2;
}

/*
 * S16 K2 C2-M06 (icewake_votelog, built in 1, off-word 0; log only): the RPMh side of the wake vote census. The BCM votes the
 * kernel recorded (icesleep_cx's table: name, the command last sent, whether withdrawn now), one line each, with the tag the
 * sleep driver gives ("pre-sleep", "withdrawn", "wake") and the milliseconds since the sleep began. Nothing is written.
 */
void hakios_iceland_rpmh_votelog(const char *tag, uint64_t ms);

void
hakios_iceland_rpmh_votelog(const char *tag, uint64_t ms)
{
	uint32_t on = 1;

	PE_parse_boot_argn("icewake_votelog", &on, sizeof(on));
	if (on == 0) {
		return;
	}
	lck_mtx_lock(&rpmh_lock);
	say("votes: %s +%llu ms: %u BCM votes recorded, %s%s\n", tag, ms, cx_rec_n, cx_withdrawn ? "withdrawn for the sleep" : "held",
	    cx_rec_n == 0 ? " (none recorded: nothing of ours to send again)" : "");
	for (unsigned i = 0; i < cx_rec_n; i++) {
		say("votes: %s +%llu ms: BCM %.8s cmd %#x %s\n", tag, ms, cx_rec[i].name, cx_rec[i].cmd,
		    cx_withdrawn ? "(withdrawn)" : "(in force)");
	}
	lck_mtx_unlock(&rpmh_lock);
}

static bool
rails(bool up)
{
	bool done = rpmh_write2(lcx_addr, up ? (uint32_t)lcx_top : 0, lmx_addr, up ? (uint32_t)lmx_top : 0);

	say("RPMh: lcx.lvl (%#x) = %d, lmx.lvl (%#x) = %d: %s\n", lcx_addr, up ? lcx_top : 0, lmx_addr, up ? lmx_top : 0,
	    done ? "done" : "NOT DONE");
	rails_held = up && done;
	return done;
}

/* ---- TrustZone ---------------------------------------------------------------------------------------------------- */

#define SCM_FN(svc, cmd)        ((1ull << 30) | (2ull << 24) | (uint64_t)(svc) << 8 | (cmd))
#define SCM_PAS_INIT_IMAGE      SCM_FN(2, 1)
#define SCM_PAS_MEM_SETUP       SCM_FN(2, 2)
#define SCM_PAS_AUTH_AND_RESET  SCM_FN(2, 5)
#define SCM_PAS_SHUTDOWN        SCM_FN(2, 6)
#define SCM_ARGS_VAL_RW         (2 | 2 << 6)
#define SCM_INTERRUPTED         1
#define SCM_WAITQ_SLEEP         2               /* qcom_scm.h: the call waits in TZ's wait queue (a1 = wq, a2 = call) */
#define SCM_V2_EBUSY            (-12)
#define SCM_WAITQ_RESUME        SCM_FN(0x24, 2) /* QCOM_SCM_SVC_WAITQ, QCOM_SCM_WAITQ_RESUME: (call context) */
#define SCM_WAITQ_WAKE          3               /* CHK V1: TZ asks the caller to acknowledge a wake (a2 = call context) */
#define SCM_WAITQ_ACK           SCM_FN(0x24, 1) /* QCOM_SCM_WAITQ_ACK: (call context) */

/*
 * Every secure-world (SiP) call of our kernel goes through this one lock, as Linux's qcom_scm_lock serialises
 * __scm_smc_do: two yielding calls in TZ at once leave one in TZ's wait queue (answer SCM_WAITQ_SLEEP), and a call
 * left there is never finished -- every later call is answered 2 (data-a-live, same SoC, patch 0227). Users: this kit
 * and the GPU kit (hakios_iceland_gpu.c, gpu_init_regs and the zap PAS calls). Not under it: PSCI (fast calls the
 * hypervisor answers) and the hypervisor watchdog pet (owner 6); the dada-only drivers (redwood_adsp / _adreno / _wifi)
 * stay off on this tablet.
 */
static LCK_GRP_DECLARE(hakios_iceland_scm_group, "iceland-scm");
LCK_MTX_DECLARE(hakios_iceland_scm_lock, &hakios_iceland_scm_group);

/* one SMC, the session register (x6) carried in and out (the QCOM_A6 quirk) */
static uint64_t
smc8(uint64_t fn, uint64_t arginfo, uint64_t a, uint64_t b, uint64_t c, uint64_t *session, uint64_t *r1,
    uint64_t *r2)
{
	register uint64_t x0 __asm__("x0") = fn;
	register uint64_t x1 __asm__("x1") = arginfo;
	register uint64_t x2 __asm__("x2") = a;
	register uint64_t x3 __asm__("x3") = b;
	register uint64_t x4 __asm__("x4") = c;
	register uint64_t x5 __asm__("x5") = 0;
	register uint64_t x6 __asm__("x6") = *session;
	register uint64_t x7 __asm__("x7") = 0;

	__asm__ volatile ("smc #0" : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3), "+r" (x4), "+r" (x5), "+r" (x6),
	    "+r" (x7) : : "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
	*session = x6;
	*r1 = x1;
	*r2 = x2;
	return x0;
}

/*
 * As __scm_smc_do: under the lock, "interrupted" resumed with the same arguments, "wait queue" resumed with
 * WAITQ_RESUME (polled every 10 ms for at most 3 s: this tablet's scm node has no wait-queue interrupt, so Linux
 * never sleeps there either -- with the lock it should not happen at all), "busy" retried after 30 ms up to 20 times.
 */
/*
 * try_only (hakios_iceland_adsp_quiesce: a panic, and also the normal reset thread with interrupts on when the DSP
 * thread has not ended in 8 s): the lock is only tried, never waited for -- held means a call is in TrustZone from a
 * core that may be stopped, and another call now would be the one left in TZ's wait queue: nothing is called then (-2).
 * try_only decides only how the lock is taken; the time bound comes from scm_in_panic() (below).
 */
/*
 * Survey item 7 (pure fix, no word): "interrupted" is resumed until TrustZone finishes the call, bounded by time, not by
 * a count of 100 (runs wav4 / wav7 / wav9: "TZ shutdown ... returns 1", then 3.6 s in the wait queue). Bounds:
 *   60 s  normal (telegdyd hakios-xnu-kernel ef28e12e0e, method only; Linux qcom_scm-smc.c resumes without a limit)
 *    3 s  try_only outside a panic (the reset path, interrupts on: loaded audio stops took 689 to over 970 ms, wav4-wav8)
 *    2 s  a panic, the debugger or interrupts off (scm_in_panic): TrustZone still makes progress there (run
 *         gain12-glmh-1: "TZ shutdown (quiesce) ... returns 0"); a normal stop needs about 0.23 s, and a panic must not
 *         stand still for a minute
 * The wait-queue polls keep their 300 rounds, inside the same bound. A call that ends unfinished (1, 2 or 3: still in
 * TrustZone, with what it points at) counts in scm_unfinished: image_done keeps the metadata pages then, never frees them.
 */
#define SCM_RESUME_NS           (60ull * NSEC_PER_SEC)
#define SCM_RESUME_TRY_NS       (3ull * NSEC_PER_SEC)
#define SCM_RESUME_PANIC_NS     (2ull * NSEC_PER_SEC)
static uint32_t scm_unfinished;

static bool
scm_in_panic(void)
{
	return panic_active() || kernel_debugger_entry_count != 0 || !ml_get_interrupts_enabled();
}

static int32_t
scm_do(const char *what, uint64_t fn, uint64_t arginfo, uint64_t a, uint64_t b, uint64_t c, uint64_t *answer,
    bool try_only)
{
	uint64_t session = 0, r0 = 0, r1 = 0, r2 = 0, bound, ns, wait_ns, in_tz = 0, lock_wait = 0;
	const bool in_panic = scm_in_panic();
	const char *bound_name = in_panic ? "panic 2 s" : try_only ? "try-only 3 s" : "60 s";
	uint32_t resumed = 0;
	int busy = 0;

	nanoseconds_to_absolutetime(in_panic ? SCM_RESUME_PANIC_NS : try_only ? SCM_RESUME_TRY_NS : SCM_RESUME_NS, &bound);
	do {
		uint64_t f = fn, ai = arginfo, x2 = a, x3 = b, x4 = c, t0;
		const uint64_t t_lock = mach_absolute_time();
		int waits = 0;

		session = 0;                    /* a new call after "busy" starts with x6 = 0 (Linux __scm_smc_do_quirk) */

		if (!try_only) {
			lck_mtx_lock(&hakios_iceland_scm_lock);
		} else if (!lck_mtx_try_lock(&hakios_iceland_scm_lock)) {
			say("TZ %s: another call holds TrustZone's lock: not called\n", what);
			*answer = ~0ull;
			return -2;
		}
		t0 = mach_absolute_time();      /* the bound and the time in TrustZone start under the lock; the wait is its own */
		lock_wait += t0 - t_lock;
		for (;;) {
			r0 = smc8(f, ai, x2, x3, x4, &session, &r1, &r2);
			if (mach_absolute_time() - t0 >= bound) {
				break;
			}
			if (r0 == SCM_INTERRUPTED) {
				f = SCM_INTERRUPTED;
				resumed++;
				continue;
			}
			if (r0 == SCM_WAITQ_SLEEP && waits < 300) {
				if (waits++ == 0) {
					say("TZ %s: put in TZ's wait queue (wq %#llx, call %#llx): resumed every 10 ms\n", what, r1, r2);
				}
				delay_for_interval(10, NSEC_PER_MSEC);
				f = SCM_WAITQ_RESUME;
				ai = 1;
				x2 = r2;
				x3 = x4 = 0;
				session = 0;
				continue;
			}
			/*
			 * CHK V1 (pure fix): "wake" (QCOM_SCM_WAITQ_WAKE, 3) is acknowledged with WAITQ_ACK (svc 0x24 cmd 1, the
			 * call context of x2), whose answer is the call's own, as UniXNU-caihong 9977d5de package/PadQualcommScm.h
			 * :32-37 (BSD-2-Clause-Patent) does; before, a 3 ended the call as a failure.
			 */
			if (r0 == SCM_WAITQ_WAKE && waits < 300) {
				if (waits++ == 0) {
					say("TZ %s: wait-queue wake (call %#llx): acknowledged\n", what, r2);
				}
				f = SCM_WAITQ_ACK;
				ai = 1;
				x2 = r2 & 0xffffffffull;
				x3 = x4 = 0;
				session = 0;
				continue;
			}
			break;
		}
		in_tz += mach_absolute_time() - t0;
		lck_mtx_unlock(&hakios_iceland_scm_lock);
		if ((int32_t)r0 == SCM_V2_EBUSY && busy < 20) {
			delay_for_interval(30, NSEC_PER_MSEC);
		}
	} while ((int32_t)r0 == SCM_V2_EBUSY && busy++ < 20);
	*answer = r1;
	absolutetime_to_nanoseconds(in_tz, &ns);
	absolutetime_to_nanoseconds(lock_wait, &wait_ns);
	if (r0 == SCM_INTERRUPTED || r0 == SCM_WAITQ_SLEEP || r0 == SCM_WAITQ_WAKE) {
		scm_unfinished++;
		say("TZ %s: not finished (answer %llu) after %u times resumed, %llu ms (%s bound): left in TrustZone, its pages "
		    "kept (%u so far)\n", what, r0, resumed, ns / NSEC_PER_MSEC, bound_name,
		    scm_unfinished);
	}
	say("TZ %s (%#llx, %#llx, %#llx): returns %d, answer %#llx; %u times resumed, %llu.%llu ms, lock wait %llu.%llu ms, "
	    "busy %d times\n",
	    what, a, b, c, (int32_t)r0, r1, resumed, ns / NSEC_PER_MSEC, ns / (NSEC_PER_MSEC / 10) % 10,
	    wait_ns / NSEC_PER_MSEC, wait_ns / (NSEC_PER_MSEC / 10) % 10, busy);
	return r0 == SCM_INTERRUPTED || r0 == SCM_WAITQ_SLEEP ? -1 : (int32_t)r0;
}

static int32_t
scm(const char *what, uint64_t fn, uint64_t arginfo, uint64_t a, uint64_t b, uint64_t c, uint64_t *answer)
{
	return scm_do(what, fn, arginfo, a, b, c, answer, false);
}

static bool
scm_ok(const char *what, uint64_t fn, uint64_t arginfo, uint64_t a, uint64_t b, uint64_t c)
{
	uint64_t answer = ~0ull;

	return scm(what, fn, arginfo, a, b, c, &answer) == 0 && answer == 0;
}

/* ---- the images ---------------------------------------------------------------------------------------------------- */

struct elf32_ehdr {
	uint8_t ident[16];
	uint16_t type, machine;
	uint32_t version, entry, phoff, shoff, flags;
	uint16_t ehsize, phentsize, phnum, shentsize, shnum, shstrndx;
};
struct elf32_phdr {
	uint32_t type, offset, vaddr, paddr, filesz, memsz, flags, align;
};
#define PH_IS_HASH(f)           (((f) >> 24 & 7) == 2)
#define PH_RELOCATABLE          (1u << 27)
#define MAX_PH                  80

/*
 * ---- the images' source: iceadsp_image() ----------------------------------------------------------------------------
 * Every file the ADSP layer takes from outside the kernel comes through this one function: the two images today, the
 * sensor tree's files (the FastRPC file server) once the delivery the owner picks exists. Today's source: /chosen's
 * {physical address, size} pairs, "hakios,adsp-fw" / "hakios,adsp-dtb" (U-Boot + a loader of the iPadOS chain; the
 * UniXNU chain's ADT has neither). The mapping is made once and kept (as image_find always did).
 */
static const struct {
	const char *name, *prop;
} iceadsp_chosen[] = { { "adsp.mbn", "hakios,adsp-fw" }, { "adsp_dtb.mbn", "hakios,adsp-dtb" } };
static struct {
	vm_offset_t va;
	uint64_t pa, size;
} iceadsp_chosen_map[sizeof(iceadsp_chosen) / sizeof(iceadsp_chosen[0])];

/*
 * The private pack (the owner's delivery (a); made by runs/w3-audio/scripts/mk-adsp-pack.py, linked by hakios-macos'
 * xnu-build.sh as XNU_ADSP_PACK_OBJECT, strong over these weak empty defaults): "ICEADSP1", u32 count, u32 0, then per
 * entry char name[48], u64 size, u64 zsize, u8 sha256[32] and one zlib stream padded to 8 -- adsp.mbn, adsp_dtb.mbn and
 * sensors.tar (the sensor tree's sensors/, odm/, socinfo/ as ustar). It is read where it lies, in __BOOTDATA: this kernel never
 * gives that segment back (osfmk/arm64/arm_vm_init.c arm_vm_static_segment_releasable; g_chan and g_rxi below are in it too), so
 * the copy of its 25 MB that was made of it at the start until P123-T4 only took memory. Each entry is inflated on its first use
 * and checked against its sha256; sensors.tar is kept, the two images go once the DSP runs (adsp_pack_drop). No pack: /chosen as
 * before.
 */
__attribute__((weak, visibility("hidden"))) const uint8_t native_adsp_pack[8] = { 0 };
__attribute__((weak, visibility("hidden"))) const uint64_t native_adsp_pack_size = 0;
#define ADSP_PACK_ENTRIES       4
static struct {
	const uint8_t *data;
	uint64_t size;
	bool bad;
} adsp_pack_out[ADSP_PACK_ENTRIES];

/* a pack is linked in, and it is one this knows */
static bool
adsp_pack_there(void)
{
	return native_adsp_pack_size >= 16 && memcmp(native_adsp_pack, "ICEADSP1", 8) == 0;
}

/* zlib's state from kalloc, its size in front (as kern_exec.c's addon inflate) */
static voidpf
adsp_zalloc(voidpf opaque __unused, uInt items, uInt size)
{
	size_t bytes = (size_t)items * size + 16;
	uint8_t *block = kalloc_data(bytes, Z_WAITOK | Z_ZERO);

	if (block == NULL) {
		return Z_NULL;
	}
	memcpy(block, &bytes, sizeof(bytes));
	return block + 16;
}

static void
adsp_zfree(voidpf opaque __unused, voidpf address)
{
	uint8_t *block = (uint8_t *)address - 16;
	size_t bytes = 0;

	memcpy(&bytes, block, sizeof(bytes));
	kfree_data(block, bytes);
}

/* entry name of the pack, inflated (once) and checked: false if absent or bad (adsp_pack_lock held) */
static bool
adsp_pack_entry_locked(const char *name, const uint8_t **ptr, uint64_t *len)
{
	const uint8_t *pack = native_adsp_pack;
	uint64_t at = 16;
	uint32_t count;

	if (!adsp_pack_there()) {
		return false;
	}
	memcpy(&count, pack + 8, 4);
	for (uint32_t i = 0; i < count && i < ADSP_PACK_ENTRIES && at + 48 + 16 + 32 <= native_adsp_pack_size; i++) {
		uint64_t size, zsize;
		const uint8_t *h = pack + at;

		memcpy(&size, h + 48, 8);
		memcpy(&zsize, h + 56, 8);
		if (h[47] != 0 || zsize > native_adsp_pack_size - at - 96) {
			say("pack: entry %u is damaged: nothing more read\n", i);
			return false;
		}
		if (strcmp((const char *)h, name) != 0) {
			at += (96 + zsize + 7) & ~7ull;
			continue;
		}
		if (adsp_pack_out[i].bad) {
			return false;
		}
		if (adsp_pack_out[i].data == NULL) {
			vm_offset_t va = 0;
			z_stream zs;
			uint8_t sum[SHA256_DIGEST_LENGTH];
			SHA256_CTX ctx;
			int rc;

			if (size == 0 || size > 128ull * 1024 * 1024 || kmem_alloc(kernel_map, &va, round_page(size),
			    KMA_KOBJECT | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
				say("pack: %s: no memory for %llu B\n", name, size);
				adsp_pack_out[i].bad = true;
				return false;
			}
			bzero(&zs, sizeof(zs));
			zs.zalloc = adsp_zalloc;
			zs.zfree = adsp_zfree;
			zs.next_in = (Bytef *)(uintptr_t)(h + 96);
			zs.avail_in = (uInt)zsize;
			zs.next_out = (Bytef *)va;
			zs.avail_out = (uInt)size;
			rc = inflateInit(&zs);
			if (rc == Z_OK) {
				rc = inflate(&zs, Z_FINISH);
				inflateEnd(&zs);
			}
			SHA256_Init(&ctx);
			SHA256_Update(&ctx, (const void *)va, (size_t)size);
			SHA256_Final(sum, &ctx);
			if (rc != Z_STREAM_END || zs.total_out != size || memcmp(sum, h + 64, sizeof(sum)) != 0) {
				say("pack: %s does not unpack as recorded (%d, %llu of %llu B, sha256 %s): not used\n", name, rc,
				    (uint64_t)zs.total_out, size, memcmp(sum, h + 64, sizeof(sum)) ? "DIFFERS" : "ok");
				kmem_free(kernel_map, va, round_page(size));
				adsp_pack_out[i].bad = true;
				return false;
			}
			adsp_pack_out[i].data = (const uint8_t *)va;
			adsp_pack_out[i].size = size;
			say("pack: %s: %llu B unpacked from %llu, sha256 %02x%02x%02x%02x... as recorded\n", name, size, zsize,
			    sum[0], sum[1], sum[2], sum[3]);
		}
		*ptr = adsp_pack_out[i].data;
		*len = adsp_pack_out[i].size;
		return true;
	}
	return false;
}

static LCK_GRP_DECLARE(adsp_pack_grp, "iceadsp-pack");
static LCK_MTX_DECLARE(adsp_pack_lock, &adsp_pack_grp);

/* the same, one caller at a time (the kit's or service's thread, the file server, iceadsp_pack_test) */
static bool
adsp_pack_entry(const char *name, const uint8_t **ptr, uint64_t *len)
{
	bool ok;

	lck_mtx_lock(&adsp_pack_lock);
	ok = adsp_pack_entry_locked(name, ptr, len);
	lck_mtx_unlock(&adsp_pack_lock);
	return ok;
}

/* a member of the pack's sensors.tar (ustar: 512-byte headers, name at 0, size in octal at 124, prefix at 345) */
static bool
adsp_pack_tar_member(const char *name, const uint8_t **ptr, uint64_t *len)
{
	const uint8_t *tar;
	uint64_t tlen, at = 0;

	if (!adsp_pack_entry("sensors.tar", &tar, &tlen)) {
		return false;
	}
	while (at + 512 <= tlen && tar[at] != 0) {
		char full[256];
		uint64_t size = 0;

		for (int k = 124; k < 136 && tar[at + k] >= '0' && tar[at + k] <= '7'; k++) {
			size = size * 8 + (uint64_t)(tar[at + k] - '0');
		}
		if (tar[at + 345] != 0) {
			snprintf(full, sizeof(full), "%.155s/%.100s", (const char *)tar + at + 345, (const char *)tar + at);
		} else {
			snprintf(full, sizeof(full), "%.100s", (const char *)tar + at);
		}
		if (size > tlen - at - 512) {
			return false;
		}
		if ((tar[at + 156] == '0' || tar[at + 156] == 0) && strcmp(full, name) == 0) {
			*ptr = tar + at + 512;
			*len = size;
			return true;
		}
		at += 512 + ((size + 511) & ~511ull);
	}
	return false;
}

bool
iceadsp_image(const char *name, const uint8_t **ptr, uint64_t *len)
{
	if (adsp_pack_there()) {
		if (adsp_pack_entry(name, ptr, len) || adsp_pack_tar_member(name, ptr, len)) {
			return true;
		}
		if (strcmp(name, "adsp.mbn") == 0 || strcmp(name, "adsp_dtb.mbn") == 0) {
			say("%s: not in the pack (or not usable): /chosen is asked\n", name);
		}
	}
	for (size_t i = 0; i < sizeof(iceadsp_chosen) / sizeof(iceadsp_chosen[0]); i++) {
		DTEntry chosen;
		void const *prop = NULL;
		unsigned int size = 0;
		uint64_t words[2];

		if (strcmp(name, iceadsp_chosen[i].name) != 0) {
			continue;
		}
		if (iceadsp_chosen_map[i].va == 0) {
			if (SecureDTLookupEntry(NULL, "/chosen", &chosen) != kSuccess ||
			    SecureDTGetProperty(chosen, iceadsp_chosen[i].prop, &prop, &size) != kSuccess || size < 16) {
				say("%s: no /chosen/%s (U-Boot did not load it, or the loader did not pass it)\n", name,
				    iceadsp_chosen[i].prop);
				return false;
			}
			memcpy(words, prop, 16);
			if (words[0] == 0 || words[1] < 4096 || words[1] > 128ull * 1024 * 1024 || (words[0] & 0xfff)) {
				say("%s: /chosen/%s = %#llx, %#llx: not usable\n", name, iceadsp_chosen[i].prop, words[0], words[1]);
				return false;
			}
			/*
			 * Plain RAM U-Boot wrote through its caches (and the loader wrote back): mapped cacheable, so the reads are
			 * coherent with any line still cached and fast. (WCOMB outside the kernel's window would be Device memory.)
			 * Still read a byte at a time (file_read / fbyte).
			 */
			iceadsp_chosen_map[i].va = ml_io_map_unmappable(words[0], (words[1] + 0x3fff) & ~0x3fffull,
			    VM_WIMG_COPYBACK);
			if (iceadsp_chosen_map[i].va == 0) {
				return false;
			}
			iceadsp_chosen_map[i].pa = words[0];
			iceadsp_chosen_map[i].size = words[1];
			say("%s: /chosen/%s: %llu bytes at %#llx\n", name, iceadsp_chosen[i].prop, words[1], words[0]);
		}
		*ptr = (const uint8_t *)iceadsp_chosen_map[i].va;
		*len = iceadsp_chosen_map[i].size;
		return true;
	}
	return false;
}

/*
 * ---- the DSP's two regions are not this kernel's RAM ----------------------------------------------------------------
 * q6-adsp-dtb@a1380000 + 0x80000 and adspslpi@a1400000 + 0x5000000 (kaanapali.dtsi, no-map). On the UniXNU chain the
 * loader's runs of memory outside the window start at 0xa6400000, the end of adspslpi (every run's "memory outside the
 * span: run 0 0xa6400000"), and the window is at 0x8c0004000: the regions are neither. Checked before every PAS call
 * that hands TrustZone a region (image_load): a page in the window or adopted outside it (pmap_valid_page, as icepcie's
 * lowdma check) refuses the whole load, with nothing sent.
 */
extern unsigned long gPhysBase, gPhysSize;
extern boolean_t pmap_valid_page(ppnum_t pn);

static bool
dsp_region_free(const char *name, uint64_t pa, uint64_t size)
{
	for (uint64_t a = pa & ~(uint64_t)PAGE_MASK; a < pa + size; a += PAGE_SIZE) {
		if ((a >= gPhysBase && a < (uint64_t)gPhysBase + gPhysSize) || pmap_valid_page((ppnum_t)atop_64(a))) {
			say("%s: REFUSED: its region %#llx + %#llx holds page %#llx, which is this kernel's memory (window %#lx + "
			    "%#lx or adopted outside it): no PAS call\n", name, pa, size, a, gPhysBase, gPhysSize);
			return false;
		}
	}
	say("%s: region %#llx + %#llx checked page by page: not this kernel's memory (window %#lx + %#lx, no page adopted "
	    "outside it)\n", name, pa, size, gPhysBase, gPhysSize);
	return true;
}

struct image {
	const char *name;
	uint64_t pa, size;
	vm_offset_t va;                 /* the file, mapped */
	uint32_t pas;
	uint64_t region, region_size;
	struct elf32_phdr ph[MAX_PH];
	uint32_t phnum, hash, min_addr, max_addr;
	vm_offset_t meta;               /* the metadata buffer (meta_bytes(): contiguous pages), kept until the auth */
	vm_offset_t meta_nc;            /* the same pages, non-cacheable: written only through this */
	bool loaded;
	bool pas_init;                  /* TrustZone took its init image: a PAS shutdown of its id is due (in the padding) */
	bool meta_given;                /* item 7: the metadata went to TrustZone, when scm_unfinished was meta_unfinished0 */
	uint32_t meta_unfinished0;
};
static struct image main_image = { .name = "adsp.mbn", .pas = PAS_ADSP, .region = ADSP_MEM, .region_size = ADSP_MEM_SIZE };
static struct image dtb_image = { .name = "adsp_dtb.mbn", .pas = PAS_ADSP_DTB, .region = DTB_MEM,
	                          .region_size = DTB_MEM_SIZE };

static uint8_t
fbyte(const struct image *im, uint64_t at)
{
	return at < im->size ? *(volatile uint8_t *)(im->va + at) : 0;
}

static void
file_read(const struct image *im, uint64_t at, void *to, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++) {
		((uint8_t *)to)[i] = fbyte(im, at + i);
	}
}

static bool
image_find(struct image *im)
{
	const uint8_t *file = NULL;
	uint64_t len = 0;
	struct elf32_ehdr eh;

	if (!iceadsp_image(im->name, &file, &len)) {
		return false;
	}
	im->va = (vm_offset_t)file;
	im->size = len;
	im->pa = 0;
	for (size_t i = 0; i < sizeof(iceadsp_chosen) / sizeof(iceadsp_chosen[0]); i++) {
		if (iceadsp_chosen_map[i].va == im->va) {
			im->pa = iceadsp_chosen_map[i].pa;      /* (for the lines only) */
		}
	}
	file_read(im, 0, &eh, sizeof(eh));
	if (memcmp(eh.ident, "\177ELF\1\1", 6) != 0 || eh.phentsize != 32 || eh.phnum == 0 || eh.phnum > MAX_PH ||
	    (uint64_t)eh.phoff + 32ull * eh.phnum > im->size) {
		say("%s at %#llx (%llu bytes): not an ELF32 image this knows (phnum %u)\n", im->name, im->pa, im->size, eh.phnum);
		return false;
	}
	im->phnum = eh.phnum;
	im->hash = ~0u;
	im->min_addr = ~0u;
	im->max_addr = 0;
	for (uint32_t i = 0; i < eh.phnum; i++) {
		struct elf32_phdr *p = &im->ph[i];

		file_read(im, eh.phoff + 32ull * i, p, 32);
		if (PH_IS_HASH(p->flags)) {
			im->hash = i;
		} else if (p->type == 1 && p->memsz != 0) {
			im->min_addr = LESSER(im->min_addr, p->paddr);
			im->max_addr = GREATER(im->max_addr, p->paddr + p->memsz);
			if (!(p->flags & PH_RELOCATABLE) || (uint64_t)p->offset + p->filesz > im->size) {
				say("%s: segment %u is not relocatable or beyond the file\n", im->name, i);
				return false;
			}
		}
	}
	im->max_addr = (im->max_addr + 0xfff) & ~0xfffu;
	if (im->hash == ~0u || im->min_addr == ~0u || im->max_addr - im->min_addr > im->region_size ||
	    (uint64_t)im->ph[im->hash].offset + im->ph[im->hash].filesz > im->size) {
		say("%s: hash segment %u, span %#x..%#x: does not fit its region (%#llx)\n", im->name, im->hash, im->min_addr,
		    im->max_addr, im->region_size);
		return false;
	}
	say("%s: %llu bytes at %#llx, %u program headers, hash segment %u (%u bytes), span %#x..%#x -> region %#llx "
	    "(%#x of %#llx)\n", im->name, im->size, im->pa, im->phnum, im->hash, im->ph[im->hash].filesz, im->min_addr,
	    im->max_addr, im->region, im->max_addr - im->min_addr, im->region_size);
	return true;
}

/*
 * qcom_mdt_pas_init + qcom_mdt_load_no_init: metadata to TrustZone (init image), the region (mem setup), then, with
 * `copy`, the segments copied in (and read back). m_init/m_mem/m_copy: the progress marks of the three steps.
 * The metadata page: as qcom_scm_pas_init_image's dma_alloc_coherent buffer, written through a non-cacheable view only
 * (TrustZone protects it during the call: a dirty cached line written back then is an XPU violation).
 */
/*
 * The metadata buffer's size: the ELF header + program headers + hash segment, in whole pages. Tablet run w3-audio-1:
 * adsp.mbn's is 8124 B (54 headers + a 6344-byte hash segment), more than the 4 KB page this used to be. Capped at
 * 64 KB (qcom_mdt_read_metadata's are a few KB; a larger one is not an image this knows).
 */
#define META_MAX                0x10000u

static vm_size_t
meta_bytes(const struct image *im)
{
	return round_page((vm_size_t)(52 + 32 * im->phnum) + im->ph[im->hash].filesz);
}

static bool
image_load(struct image *im, bool copy, unsigned m_init, unsigned m_mem, unsigned m_copy)
{
	uint32_t ehdr_size = 52 + 32 * im->phnum, hash_size = im->ph[im->hash].filesz, meta_size = ehdr_size + hash_size;
	vm_size_t meta_alloc = meta_bytes(im);
	vm_offset_t region;
	uint64_t written = 0, wrong = 0;

	if (meta_size > META_MAX) {
		say("%s: metadata of %u bytes is more than %u: not an image this knows\n", im->name, meta_size, META_MAX);
		mark(m_init, MARK_FAIL);
		return false;
	}
	if (!dsp_region_free(im->name, im->region, im->region_size)) {
		mark(m_init, MARK_FAIL);
		return false;
	}
	/* physically contiguous, as qcom_scm_pas_init_image's dma_alloc_coherent buffer: TrustZone gets one address */
	if (kmem_alloc_contig(kernel_map, &im->meta, meta_alloc, PAGE_MASK, 0, 0, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
	    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		im->meta = 0;
		say("%s: no contiguous %lu bytes for its metadata\n", im->name, (unsigned long)meta_alloc);
		mark(m_init, MARK_FAIL);
		return false;
	}
	for (vm_offset_t line = im->meta; line < im->meta + meta_alloc; line += 64) {
		__asm__ volatile ("dc civac, %0" : : "r" (line) : "memory");
	}
	settle();
	im->meta_nc = ml_io_map_unmappable((vm_offset_t)kvtophys(im->meta), meta_alloc, VM_WIMG_WCOMB);
	if (im->meta_nc == 0) {
		mark(m_init, MARK_FAIL);
		return false;
	}
	file_read(im, 0, (void *)im->meta_nc, ehdr_size);
	file_read(im, im->ph[im->hash].offset, (void *)(im->meta_nc + ehdr_size), hash_size);
	settle();
	mark(m_init, MARK_BUSY);
	say("%s: metadata %u bytes (headers %u + hash %u) in %lu contiguous bytes at %#llx\n", im->name, meta_size, ehdr_size,
	    hash_size, (unsigned long)meta_alloc, (uint64_t)kvtophys(im->meta));
	im->meta_given = true;
	im->meta_unfinished0 = scm_unfinished;
	if (!scm_ok("init image", SCM_PAS_INIT_IMAGE, SCM_ARGS_VAL_RW, im->pas, kvtophys(im->meta), 0)) {
		say("%s: TrustZone does not take it\n", im->name);
		mark(m_init, MARK_FAIL);
		return false;
	}
	im->pas_init = true;
	mark(m_init, MARK_OK);
	mark(m_mem, MARK_BUSY);
	if (!scm_ok("mem setup", SCM_PAS_MEM_SETUP, 3, im->pas, im->region, im->max_addr - im->min_addr)) {
		say("%s: TrustZone does not take its region\n", im->name);
		mark(m_mem, MARK_FAIL);
		return false;
	}
	mark(m_mem, MARK_OK);
	if (!copy) {
		say("%s: accepted by TrustZone; not copied (this level)\n", im->name);
		return true;
	}
	mark(m_copy, MARK_BUSY);
	region = ml_io_map_unmappable(im->region, im->region_size, VM_WIMG_WCOMB);
	if (region == 0) {
		mark(m_copy, MARK_FAIL);
		return false;
	}
	for (uint32_t i = 0; i < im->phnum; i++) {
		const struct elf32_phdr *p = &im->ph[i];
		vm_offset_t to;

		if (p->type != 1 || PH_IS_HASH(p->flags) || p->memsz == 0) {
			continue;
		}
		to = region + (p->paddr - im->min_addr);
		for (uint32_t at = 0; at < p->memsz; at++) {
			*(volatile uint8_t *)(to + at) = at < p->filesz ? fbyte(im, (uint64_t)p->offset + at) : 0;
		}
		written += p->memsz;
	}
	settle();
	for (uint32_t i = 0; i < im->phnum; i++) {
		const struct elf32_phdr *p = &im->ph[i];
		vm_offset_t to = region + (p->paddr - im->min_addr);

		if (p->type != 1 || PH_IS_HASH(p->flags) || p->memsz == 0) {
			continue;
		}
		for (uint32_t at = 0; at < p->filesz; at++) {
			wrong += *(volatile uint8_t *)(to + at) != fbyte(im, (uint64_t)p->offset + at);
		}
	}
	ml_io_unmap(region, im->region_size);
	say("%s: %llu bytes into %#llx, read back: %llu differ\n", im->name, written, im->region, wrong);
	im->loaded = wrong == 0;
	mark(m_copy, im->loaded ? MARK_OK : MARK_FAIL);
	return im->loaded;
}

/*
 * Item 7: a TZ call left unfinished since the metadata went to TrustZone (scm_unfinished moved) may still read it: the
 * pages are kept for good (counted and printed), never freed. Only the non-cacheable view goes (the pages stay).
 */
static uint32_t meta_kept;

static void
image_done(struct image *im)
{
	if (im->meta_nc != 0) {
		ml_io_unmap(im->meta_nc, meta_bytes(im));
		im->meta_nc = 0;
	}
	if (im->meta != 0 && im->meta_given && scm_unfinished != im->meta_unfinished0) {
		meta_kept++;
		say("%s: metadata %#llx (%lu bytes) kept: a TZ call was left unfinished and may still read it (%u kept)\n",
		    im->name, (uint64_t)kvtophys(im->meta), (unsigned long)meta_bytes(im), meta_kept);
	} else if (im->meta != 0) {
		kmem_free(kernel_map, im->meta, meta_bytes(im));
	}
	im->meta = 0;
	im->meta_given = false;
}

/*
 * P123-T4: the DSP runs, so its two images (41 MB) are in its own memory, checked by TrustZone, and what the pack was unpacked to for
 * that is needed no more: given back, as Linux and UniXNU-sheng do. A later start of the DSP unpacks them again (image_find). An
 * image of /chosen is not the kernel's to give back and stays.
 */
static void
adsp_pack_drop(void)
{
	uint64_t given = 0;

	lck_mtx_lock(&adsp_pack_lock);
	for (unsigned i = 0; i < ADSP_PACK_ENTRIES; i++) {
		const vm_offset_t va = (vm_offset_t)adsp_pack_out[i].data;
		struct image *im = va == 0 ? NULL : va == main_image.va ? &main_image : va == dtb_image.va ? &dtb_image : NULL;

		if (im != NULL) {
			im->va = im->size = 0;
			adsp_pack_out[i].data = NULL;
			kmem_free(kernel_map, va, round_page(adsp_pack_out[i].size));
			given += round_page(adsp_pack_out[i].size);
		}
	}
	lck_mtx_unlock(&adsp_pack_lock);
	say("pack: the DSP runs: %llu KB of its unpacked images given back\n", given / 1024);
}

/* ---- all of it together ------------------------------------------------------------------------------------------- */

/*
 * ---- GLINK over SMEM with the DSP (levels 7-9) --------------------------------------------------------------------
 * The DT's remoteproc_adsp glink-edge: qcom,remote-pid 2, label "lpass", IPCC client LPASS (3) signal GLINK_QMP (0)
 * both ways. qcom_glink_smem_register (run by Linux as the remoteproc's subdevice, right after the start): item 478 =
 * the descriptor (32 bytes: tx tail, tx head, rx tail, rx head), 479 = our fifo (16 KB, ours to make), 480 = the DSP's
 * fifo (the DSP makes it; looked up when needed); our rx tail and tx head set to 0, then qcom_glink_native_probe sends
 * VERSION 1 with feature INTENT_REUSE. qcom_glink_native_rx: 8-byte messages {cmd, param1, param2} + payload, all
 * 8-aligned. Polled, no interrupt.
 *   level 7: listen: version answered, the DSP's OPENs listed and left unanswered.
 *   level 8: + the DSP's "IPCRTR", "adsp_apps" and "glink_ssr" answered as qcom_glink_rx_open + the drivers' endpoint
 *            create do (OPEN_ACK with its id, then our OPEN with our id), and once the DSP acks ours, receive intents
 *            offered as qcom_glink_announce_create (one INTENT message each) -- from one table of 48 intents of 1 KB
 *            (data-a-live's lesson: 24 was too few), 24 / 16 / 8; data assembled, RX_DONE_W_REUSE; its intents kept for
 *            our sends (RX_INTENT_REQ when none fits); our channels closed again at the end (qcom_glink_native_remove).
 *   level 9: + QRTR on "IPCRTR" (net/qrtr: af_qrtr.c v1 header, ns.c): our HELLO from node 1 port CTRL to the DSP's
 *            node (0xffffffff until known, as qrtr_hello_work), its HELLO taken, and the NEW_SERVER announcements its
 *            name service sends to a new peer listed (service, instance, node, port). (A NEW_LOOKUP to a remote name
 *            service is refused by ns.c -- lookups are a local client's -- so the announcements are the list.)
 */
#define ITEM_GLINK_DESC         478
#define ITEM_GLINK_TX           479             /* SMEM_GLINK_NATIVE_XPRT_FIFO_0 */
#define ITEM_GLINK_RX           480             /* SMEM_GLINK_NATIVE_XPRT_FIFO_1 */
#define IPCC_SIGNAL_GLINK       0
#define GD_TX_TAIL              0
#define GD_TX_HEAD              4
#define GD_RX_TAIL              8
#define GD_RX_HEAD              12
#define GLINK_TX_SIZE           16384u
#define GLINK_RESERVE           16u
#define G_FEATURE_INTENT_REUSE  1u
#define G_INTENTS               48
#define G_INTENT_SIZE           1024u
#define G_CHANNELS              16
#define G_REMOTE_INTENTS        160             /* (adsp_apps: the DSP offers 116 small ones: ipad17c) */
enum {
	GC_VERSION = 0, GC_VERSION_ACK = 1, GC_OPEN = 2, GC_CLOSE = 3, GC_OPEN_ACK = 4, GC_INTENT = 5, GC_RX_DONE = 6,
	GC_INTENT_REQ = 7, GC_INTENT_REQ_ACK = 8, GC_TX_DATA = 9, GC_ZERO_COPY = 10, GC_CLOSE_ACK = 11, GC_TX_DATA_CONT = 12,
	GC_READ_NOTIF = 13, GC_RX_DONE_REUSE = 14, GC_SIGNALS = 15,
};

struct gmsg {
	uint16_t cmd, param1;
	uint32_t param2;
};

struct gchan {
	char name[33];
	uint32_t rcid, lcid, prio, quota;       /* lcid 0: not answered */
	bool closed, open_acked, offered, close_acked;
	unsigned messages, ri_offered;
	uint32_t ri_largest;            /* the largest intent the DSP has offered on it */
	struct {
		uint32_t id, size;
		bool there, in_use;
	} ri[G_REMOTE_INTENTS];
};

/* the channels this answers (level 8) and their share of the 48 intents (FastRPC's with the service) */
static struct {
	const char *name;
	uint32_t intents;
} g_wanted[] = { { "IPCRTR", 24 }, { "adsp_apps", 16 }, { "glink_ssr", 8 }, { "fastrpcglink-apps-dsp", 0 } };

static uint32_t g_desc, g_tx, g_tx_size, g_rx, g_rx_size, g_features = G_FEATURE_INTENT_REUSE, g_heard, g_said;
static uint32_t g_level, g_next_lcid = 1;
static bool g_agreed, g_broken, g_closing;
static struct gchan g_chan[G_CHANNELS] __attribute__((section("__BOOTDATA,__icekeep")));   /* SIZE1 R6 */
static unsigned g_nchan;
static struct {
	struct gchan *ch;
	uint32_t fill;
	uint8_t buf[G_INTENT_SIZE];
} g_rxi[G_INTENTS] __attribute__((section("__BOOTDATA,__icekeep")));   /* intent id = index + 1 (SIZE1 R6) */

static void qrtr_rx(struct gchan *ch, const uint8_t *p, uint32_t len);
static void gpr_rx(const uint8_t *p, uint32_t len);
static void frpc_rx(const uint8_t *p, uint32_t len);

static const char *
g_name(unsigned c)
{
	static const char *const n[] = { "version", "version-ack", "open", "close", "open-ack", "intent", "rx-done",
		                         "intent-req", "intent-req-ack", "data", "zero-copy", "close-ack", "data-cont",
		                         "read-notif", "rx-done-reuse", "signals" };

	return c < 16 ? n[c] : "?";
}

static uint32_t
g_word(uint32_t offset)
{
	return rd(smem + offset);
}

static uint32_t
g_avail(void)
{
	uint32_t head, tail, size = 0;

	if (g_rx == 0) {
		g_rx = find_item(ITEM_GLINK_RX, &size);
		if (g_rx == 0) {
			return 0;
		}
		g_rx_size = size;
		say("GLINK: the DSP's fifo (item %u) at %#lx, %u bytes\n", ITEM_GLINK_RX, SMEM_PHYS + g_rx, g_rx_size);
	}
	head = g_word(g_desc + GD_RX_HEAD);
	tail = g_word(g_desc + GD_RX_TAIL);
	if (g_rx_size < 64 || head >= g_rx_size || tail >= g_rx_size) {
		return 0;
	}
	return head >= tail ? head - tail : g_rx_size - tail + head;
}

static void
g_peek(void *to, uint32_t offset, uint32_t count)
{
	uint32_t at = (g_word(g_desc + GD_RX_TAIL) + offset) % g_rx_size;

	for (uint32_t i = 0; i < count; i++) {
		((uint8_t *)to)[i] = *(volatile uint8_t *)(smem + g_rx + (at + i) % g_rx_size);
	}
}

static void
g_advance(uint32_t count)
{
	poke(g_desc + GD_RX_TAIL, (g_word(g_desc + GD_RX_TAIL) + count) % g_rx_size);
}

/* a + b into our fifo, padded to 8, the head moved after the data, the DSP rung (glink_smem_tx_write + kick) */
static bool
g_write(const void *a, uint32_t al, const void *b, uint32_t bl)
{
	uint32_t head = g_word(g_desc + GD_TX_HEAD), tail = g_word(g_desc + GD_TX_TAIL), len = al + bl,
	    padded = (len + 7) & ~7u, room;

	if (head >= g_tx_size || tail >= g_tx_size) {
		say("GLINK: our fifo's head %#x / tail %#x out of range: nothing sent\n", head, tail);
		return false;
	}
	room = tail <= head ? g_tx_size - head + tail : tail - head;
	if (room < padded + GLINK_RESERVE) {
		say("GLINK: no room in our fifo (%u bytes free) for %u bytes\n", room, padded);
		iceaud_heal_mark_lost();	/* A3: the fifo (RX queue) is full */
		return false;
	}
	for (uint32_t i = 0; i < padded; i++) {
		uint8_t v = i < al ? ((const uint8_t *)a)[i] : i < len ? ((const uint8_t *)b)[i - al] : 0;

		*(volatile uint8_t *)(smem + g_tx + (head + i) % g_tx_size) = v;
	}
	settle();
	poke(g_desc + GD_TX_HEAD, (head + padded) % g_tx_size);
	ring(IPCC_CLIENT_LPASS, IPCC_SIGNAL_GLINK);
	g_said++;
	return true;
}

static bool
g_send(unsigned cmd, uint32_t p1, uint32_t p2, const void *more, uint32_t more_len)
{
	struct gmsg m = { (uint16_t)cmd, (uint16_t)p1, p2 };
	bool sent = g_write(&m, sizeof(m), more, more_len);

	/* S12-014 icequiet family 0x100 (repeating traces): the same lines every few ms in every RAM boot; with icequiet=0 they print as before, icequiet=0x100 (or the default 1) leaves them out (rx-done-reuse, ~500 each way) */
	if (!sent || (!g_quiet && !g_svc_quiet && !(hakios_icequiet(0x100u) && strcmp(g_name(cmd), "rx-done-reuse") == 0))) {
		say("GLINK > %s %u %#x%s\n", g_name(cmd), p1, p2, sent ? "" : ": NOT SENT");
	}
	return sent;
}

static struct gchan *
g_by_rcid(uint32_t rcid)
{
	for (unsigned i = 0; i < g_nchan; i++) {
		if (g_chan[i].rcid == rcid && !g_chan[i].closed) {
			return &g_chan[i];
		}
	}
	return NULL;
}

static struct gchan *
g_by_lcid(uint32_t lcid)
{
	for (unsigned i = 0; lcid != 0 && i < g_nchan; i++) {
		if (g_chan[i].lcid == lcid) {
			return &g_chan[i];
		}
	}
	return NULL;
}

/* qcom_glink_rx_open (OPEN_ACK with its id) + qcom_glink_create_remote (our OPEN with our id and the name) */
static void
g_answer(struct gchan *ch, uint32_t quota)
{
	char name[40];
	uint32_t name_len = (uint32_t)strlen(ch->name) + 1;

	ch->lcid = g_next_lcid++;
	ch->quota = quota;
	(void)g_send(GC_OPEN_ACK, ch->rcid, 0, NULL, 0);
	bzero(name, sizeof(name));
	strlcpy(name, ch->name, sizeof(name));
	(void)g_send(GC_OPEN, ch->lcid, name_len, name, (name_len + 7) & ~7u);
	say("GLINK: \"%s\" answered: its channel %u, ours %u\n", ch->name, ch->rcid, ch->lcid);
}

/* qcom_glink_announce_create: the base set of intents, one INTENT message each */
static void
g_offer(struct gchan *ch)
{
	uint32_t given = 0;

	for (uint32_t i = 0; i < G_INTENTS && given < ch->quota; i++) {
		uint32_t w[2] = { G_INTENT_SIZE, i + 1 };

		if (g_rxi[i].ch != NULL) {
			continue;
		}
		g_rxi[i].ch = ch;
		g_rxi[i].fill = 0;
		if (!g_send(GC_INTENT, ch->lcid, 1, w, sizeof(w))) {
			g_rxi[i].ch = NULL;
			break;
		}
		given++;
	}
	ch->offered = true;
	say("GLINK: \"%s\" IS OPEN both ways (ours %u, theirs %u): %u intents of %u bytes offered\n", ch->name, ch->lcid,
	    ch->rcid, given, G_INTENT_SIZE);
}

/* one whole message on an open channel: QRTR at level 9, else shown */
static void
g_deliver(struct gchan *ch, const uint8_t *p, uint32_t len)
{
	ch->messages++;
	if (g_level >= 9 && strcmp(ch->name, "IPCRTR") == 0) {
		qrtr_rx(ch, p, len);
		return;
	}
	if (g_level >= 10 && strcmp(ch->name, "adsp_apps") == 0) {
		gpr_rx(p, len);
		return;
	}
	if (g_level >= 10 && strcmp(ch->name, "fastrpcglink-apps-dsp") == 0) {
		frpc_rx(p, len);
		return;
	}
	say("GLINK: data on \"%s\", %u bytes: %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x "
	    "%02x\n", ch->name, len, p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], p[8], p[9], p[10], p[11], p[12], p[13],
	    p[14], p[15]);
}

/* what the DSP has queued, as qcom_glink_native_rx */
static void
g_pump(void)
{
	while (!g_broken) {
		struct gmsg m;
		uint32_t avail = g_avail(), len = sizeof(m), w[2] = { 0, 0 };
		struct gchan *ch;

		if (avail < sizeof(m)) {
			return;
		}
		g_peek(&m, 0, sizeof(m));
		if (m.cmd == GC_OPEN) {
			len += m.param2 & 0xffff;               /* (the upper half of param2 is the priority) */
		} else if (m.cmd == GC_INTENT) {
			len += 8 * m.param2;
		} else if (m.cmd == GC_TX_DATA || m.cmd == GC_TX_DATA_CONT) {
			if (avail < 16) {
				return;
			}
			g_peek(w, 8, 8);
			len = 16 + w[0];
		}
		len = (len + 7) & ~7u;
		if (len > g_rx_size - 8) {
			say("GLINK < %s %u %#x of %u bytes: not believed; nothing more is read\n", g_name(m.cmd), m.param1, m.param2,
			    len);
			g_broken = true;
			iceaud_heal_mark_lost();	/* A3: GLINK broken (the DSP-lost edge) */
			return;
		}
		if (avail < len) {
			return;
		}
		g_heard++;
		if (m.cmd != GC_TX_DATA && m.cmd != GC_TX_DATA_CONT && m.cmd != GC_INTENT) {
			if (!(hakios_icequiet(0x100u) && strcmp(g_name(m.cmd), "rx-done-reuse") == 0)) {
				chat("GLINK < %s %u %#x\n", g_name(m.cmd), m.param1, m.param2);
			}
		}
		switch (m.cmd) {
		case GC_VERSION:
			g_advance(len);
			if (m.param1 == 1) {
				g_features &= m.param2;
			}
			if (m.param1 != 0) {
				(void)g_send(GC_VERSION_ACK, 1, g_features, NULL, 0);
			}
			break;
		case GC_VERSION_ACK:
			g_advance(len);
			if (m.param1 == 1 && m.param2 == g_features) {
				if (!g_agreed) {
					say("GLINK: VERSION 1 AGREED (features %#x)\n", g_features);
				}
				g_agreed = true;
			} else if (m.param1 != 0) {
				g_features &= m.param2;
				(void)g_send(GC_VERSION, 1, g_features, NULL, 0);
			}
			break;
		case GC_OPEN: {
			char name[33];
			uint32_t name_len = m.param2 & 0xffff, quota = 0;

			bzero(name, sizeof(name));
			g_peek(name, sizeof(m), name_len < sizeof(name) - 1 ? name_len : sizeof(name) - 1);
			g_advance(len);
			/*
			 * (After our CLOSE the DSP acks, closes its side and opens the same name again with a new id -- its
			 * service waits for a client again, as when a Linux driver unbinds: ipad16j. Not answered then.)
			 */
			for (unsigned i = 0; g_level >= 8 && !g_closing && i < sizeof(g_wanted) / sizeof(g_wanted[0]); i++) {
				if (strcmp(name, g_wanted[i].name) == 0) {
					quota = g_wanted[i].intents;
				}
			}
			say("GLINK: THE DSP OPENS \"%s\" (its channel %u, priority %u)%s\n", name, m.param1, m.param2 >> 16,
			    quota ? "" : g_closing ? ": we are closing, left unanswered (it waits for us again)" :
			    ": left unanswered");
			if (g_nchan < G_CHANNELS) {
				ch = &g_chan[g_nchan++];
				bzero(ch, sizeof(*ch));
				strlcpy(ch->name, name, sizeof(ch->name));
				ch->rcid = m.param1;
				ch->prio = m.param2 >> 16;
				if (quota != 0) {
					g_answer(ch, quota);
				}
			}
			break;
		}
		case GC_OPEN_ACK:
			g_advance(len);
			if ((ch = g_by_lcid(m.param1)) != NULL && !ch->open_acked) {
				ch->open_acked = true;
				if (!ch->offered) {
					g_offer(ch);
				}
			}
			break;
		case GC_CLOSE:
			g_advance(len);
			if ((ch = g_by_rcid(m.param1)) != NULL) {
				ch->closed = true;
				say("GLINK: the DSP closes \"%s\"\n", ch->name);
				for (unsigned i = 0; i < G_INTENTS; i++) {      /* its intents back to the table */
					if (g_rxi[i].ch == ch) {
						g_rxi[i].ch = NULL;
					}
				}
			}
			(void)g_send(GC_CLOSE_ACK, m.param1, 0, NULL, 0);
			break;
		case GC_CLOSE_ACK:
			g_advance(len);
			if ((ch = g_by_lcid(m.param1)) != NULL) {
				ch->close_acked = true;
			}
			break;
		case GC_INTENT:
			ch = g_by_rcid(m.param1);
			for (uint32_t i = 0; ch != NULL && i < m.param2; i++) {
				uint32_t iw[2];

				g_peek(iw, 8 + 8 * i, 8);
				{
					int slot = -1, smallest = -1;

					for (unsigned n = 0; n < G_REMOTE_INTENTS && slot < 0; n++) {
						if (!ch->ri[n].there || ch->ri[n].id == iw[1]) {
							slot = (int)n;
						} else if (!ch->ri[n].in_use &&
						    (smallest < 0 || ch->ri[n].size < ch->ri[smallest].size)) {
							smallest = (int)n;
						}
					}
					if (slot < 0 && smallest >= 0 && ch->ri[smallest].size < iw[0]) {
						slot = smallest;        /* (table full: a bigger one replaces the smallest free one) */
					}
					if (slot >= 0) {
						ch->ri[slot].there = true;
						ch->ri[slot].in_use = false;
						ch->ri[slot].size = iw[0];
						ch->ri[slot].id = iw[1];
					}
					if (iw[0] > ch->ri_largest) {
						ch->ri_largest = iw[0];
					}
					ch->ri_offered++;
				}
			}
			if (ch != NULL) {
				uint32_t sz = 0;

				if (m.param2 >= 1) {
					g_peek(&sz, 8, 4);
				}
				say("GLINK < intent x%u on \"%s\" (first %u bytes; %u offered on it so far, largest %u)\n", m.param2,
				    ch->name, sz, ch->ri_offered, ch->ri_largest);
			}
			g_advance(len);
			break;
		case GC_RX_DONE:
		case GC_RX_DONE_REUSE:
			ch = g_by_rcid(m.param1);
			for (unsigned n = 0; ch != NULL && n < G_REMOTE_INTENTS; n++) {
				if (ch->ri[n].there && ch->ri[n].id == m.param2) {
					ch->ri[n].in_use = false;
					ch->ri[n].there = m.cmd == GC_RX_DONE_REUSE;
				}
			}
			g_advance(len);
			break;
		case GC_INTENT_REQ: {
			/* qcom_glink_handle_intent_req: an intent of that size made and offered, then the answer */
			uint32_t granted = 0;

			g_advance(len);
			ch = g_by_rcid(m.param1);
			if (ch == NULL || ch->lcid == 0) {
				say("GLINK: an intent request on a channel not answered (%u): ignored\n", m.param1);
				break;
			}
			for (uint32_t i = 0; m.param2 <= G_INTENT_SIZE && i < G_INTENTS; i++) {
				uint32_t iw[2] = { G_INTENT_SIZE, i + 1 };

				if (g_rxi[i].ch == NULL) {
					g_rxi[i].ch = ch;
					g_rxi[i].fill = 0;
					granted = g_send(GC_INTENT, ch->lcid, 1, iw, sizeof(iw));
					break;
				}
			}
			(void)g_send(GC_INTENT_REQ_ACK, ch->lcid, granted, NULL, 0);
			break;
		}
		case GC_TX_DATA:
		case GC_TX_DATA_CONT: {
			uint32_t iid = m.param2, chunk = w[0], left = w[1];

			ch = g_by_rcid(m.param1);
			if (ch == NULL || iid == 0 || iid > G_INTENTS || g_rxi[iid - 1].ch != ch ||
			    chunk > G_INTENT_SIZE - g_rxi[iid - 1].fill) {
				say("GLINK < data of %u bytes on %u for intent %u: not one of ours or too much: dropped\n", chunk,
				    m.param1, iid);
				g_advance(len);
				break;
			}
			g_peek(g_rxi[iid - 1].buf + g_rxi[iid - 1].fill, 16, chunk);
			g_rxi[iid - 1].fill += chunk;
			g_advance(len);
			if (left == 0) {
				uint32_t whole = g_rxi[iid - 1].fill;

				g_rxi[iid - 1].fill = 0;
				if (g_features & G_FEATURE_INTENT_REUSE) {
					(void)g_send(GC_RX_DONE_REUSE, ch->lcid, iid, NULL, 0);
				} else {
					uint32_t iw[2] = { G_INTENT_SIZE, iid };

					(void)g_send(GC_RX_DONE, ch->lcid, iid, NULL, 0);
					(void)g_send(GC_INTENT, ch->lcid, 1, iw, sizeof(iw));
				}
				g_deliver(ch, g_rxi[iid - 1].buf, whole);
			}
			break;
		}
		case GC_READ_NOTIF:
			g_advance(len);
			ring(IPCC_CLIENT_LPASS, IPCC_SIGNAL_GLINK);
			break;
		case GC_INTENT_REQ_ACK:
		case GC_SIGNALS:
			g_advance(len);
			break;
		default:
			say("GLINK: a command this does not know (%u): nothing more is read\n", m.cmd);
			g_broken = true;
			iceaud_heal_mark_lost();	/* A3: GLINK broken (the DSP-lost edge) */
			return;
		}
	}
}

/* DSP1 (icedsp_irq=1): a message of the DSP's waits in its FIFO (the doorbell's miss check, after a timed-out wait) */
static bool
dsp_glink_waiting(void)
{
	return g_desc != 0 && g_rx != 0 && !g_broken && g_avail() >= 8;
}

/* one message to the DSP on an open channel, in one of its intents (qcom_glink_tx + qcom_glink_request_intent) */
static bool
g_tx_data(struct gchan *ch, const void *data, uint32_t len)
{
	struct {
		struct gmsg m;
		uint32_t chunk, left;
	} h;
	int n = -1;

	for (int pass = 0; pass < 2 && n < 0; pass++) {
		for (unsigned i = 0; i < G_REMOTE_INTENTS; i++) {
			if (ch->ri[i].there && !ch->ri[i].in_use && ch->ri[i].size >= len) {
				n = (int)i;
				break;
			}
		}
		if (n < 0 && pass == 0) {
			uint64_t t0 = now_us();

			say("GLINK: %u bytes to send on \"%s\": no free intent of the DSP's fits (largest it has offered %u): "
			    "asking for one (RX_INTENT_REQ)\n", len, ch->name, ch->ri_largest);

			(void)g_send(GC_INTENT_REQ, ch->lcid, len, NULL, 0);
			while (now_us() - t0 < 1000000ull && !g_broken) {
				bool got = false;

				g_pump();
				for (unsigned i = 0; i < G_REMOTE_INTENTS; i++) {
					got |= ch->ri[i].there && !ch->ri[i].in_use && ch->ri[i].size >= len;
				}
				if (got) {
					break;
				}
				sleep_ms(2);
			}
		}
	}
	if (n < 0) {
		say("GLINK: no intent of the DSP's for %u bytes on \"%s\": not sent\n", len, ch->name);
		iceaud_heal_mark_lost();	/* A3: no RX intent free (the queue is full) */
		return false;
	}
	h.m.cmd = GC_TX_DATA;
	h.m.param1 = (uint16_t)ch->lcid;
	h.m.param2 = ch->ri[n].id;
	h.chunk = len;
	h.left = 0;
	ch->ri[n].in_use = true;
	if (!g_write(&h, sizeof(h), data, len)) {
		ch->ri[n].in_use = false;
		return false;
	}
	chat("GLINK > data, %u bytes on \"%s\" in its intent %u\n", len, ch->name, ch->ri[n].id);
	return true;
}

/* qcom_glink_smem_register + the version qcom_glink_native_probe sends */
static bool
g_attach(void)
{
	uint32_t size = 0;

	g_desc = find_item(ITEM_GLINK_DESC, &size);
	if (g_desc == 0 && alloc_item(ITEM_GLINK_DESC, 32)) {
		g_desc = find_item(ITEM_GLINK_DESC, &size);
	}
	if (g_desc == 0 || size != 32) {
		say("GLINK: descriptor item %u: %s (%u bytes)\n", ITEM_GLINK_DESC, g_desc ? "of the wrong size" : "missing", size);
		return false;
	}
	g_tx = find_item(ITEM_GLINK_TX, &g_tx_size);
	if (g_tx == 0 && alloc_item(ITEM_GLINK_TX, GLINK_TX_SIZE)) {
		g_tx = find_item(ITEM_GLINK_TX, &g_tx_size);
	}
	if (g_tx == 0 || g_tx_size < 1024) {
		say("GLINK: our fifo item %u: %s (%u bytes)\n", ITEM_GLINK_TX, g_tx ? "too small" : "missing", g_tx_size);
		return false;
	}
	say("GLINK: descriptor at %#lx (tx tail %#x head %#x, rx tail %#x head %#x), our fifo at %#lx, %u bytes\n",
	    SMEM_PHYS + g_desc, g_word(g_desc + GD_TX_TAIL), g_word(g_desc + GD_TX_HEAD), g_word(g_desc + GD_RX_TAIL),
	    g_word(g_desc + GD_RX_HEAD), SMEM_PHYS + g_tx, g_tx_size);
	poke(g_desc + GD_RX_TAIL, 0);
	poke(g_desc + GD_TX_HEAD, 0);
	return g_send(GC_VERSION, 1, g_features, NULL, 0);
}

/* ---- QRTR on "IPCRTR" (level 9) ---- */
#define QRTR_TYPE_DATA          1
#define QRTR_TYPE_HELLO         2
#define QRTR_TYPE_BYE           3
#define QRTR_TYPE_NEW_SERVER    4
#define QRTR_TYPE_DEL_SERVER    5
#define QRTR_TYPE_DEL_CLIENT    6
#define QRTR_TYPE_RESUME_TX     7
#define QRTR_PORT_CTRL          0xfffffffeu
#define QRTR_NODE_BCAST         0xffffffffu
#define QRTR_OUR_NODE           1u              /* af_qrtr.c qrtr_local_nid */
#define QRTR_OUR_PORT           0x4000u         /* level 11's client port (af_qrtr.c's first ephemeral port) */

static uint32_t q_remote = QRTR_NODE_BCAST, q_packets, q_resume_node, q_resume_port, q_resume_due;
static void ssc_qmi(const uint8_t *p, uint32_t len);
/* the ADSP service's side of QRTR (iceadsp=1; see "the ADSP service" below) */
static struct gchan *q_ch;              /* the service's IPCRTR channel (the kit's level 11 uses s_ch) */
static void svc_server(uint32_t service, uint32_t instance, uint32_t node, uint32_t port, bool gone);
static bool svc_packet(uint32_t node, uint32_t port, uint32_t dst_port, const uint8_t *data, uint32_t len, bool confirm);
/* laneD: the share (iceadsp_share=1; see svc_shared_init) */
extern int PE_iceland_laned(char id);
static bool svc_shared(void);
static void svc_shared_init(uint32_t kit);
static void svc_shared_poll(struct gchan *ipcrtr);
static void svc_shared_end(bool crashed);
static bool q_hello_heard, q_hello_sent;
static struct {
	uint32_t service, instance, node, port;
	bool gone;
} q_srv[48];
static unsigned q_nsrv;

static uint32_t
le32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint32_t
le16(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8;
}

/* qrtr_endpoint_post: a v1 or v2 header, then (control packets) struct qrtr_ctrl_pkt */
static void
qrtr_rx(__unused struct gchan *ch, const uint8_t *p, uint32_t len)
{
	uint32_t type, src_node, src_port, dst_node, dst_port, size, hl, confirm;
	const uint8_t *c;

	q_packets++;
	if (len >= 32 && le32(p) == 1) {
		type = le32(p + 4);
		src_node = le32(p + 8);
		src_port = le32(p + 12);
		confirm = le32(p + 16);
		size = le32(p + 20);
		dst_node = le32(p + 24);
		dst_port = le32(p + 28);
		hl = 32;
	} else if (len >= 16 && p[0] == 3) {
		type = p[1];
		confirm = p[2] & 1;
		hl = 16 + p[3];
		size = le32(p + 4);
		src_node = le16(p + 8);
		src_port = le16(p + 10);
		dst_node = le16(p + 12);
		dst_port = le16(p + 14);
		src_port = src_port == 0xfffe ? QRTR_PORT_CTRL : src_port;
		dst_port = dst_port == 0xfffe ? QRTR_PORT_CTRL : dst_port;
	} else {
		say("QRTR: a packet of %u bytes with version %#x: not known\n", len, len >= 4 ? le32(p) : 0);
		return;
	}
	if (hl > len || size > len - hl) {
		say("QRTR: header %u + %u bytes in a packet of %u: dropped\n", hl, size, len);
		return;
	}
	c = p + hl;
	switch (type) {
	case QRTR_TYPE_HELLO:
		say("QRTR < HELLO from node %u port %#x (to %u:%#x)\n", src_node, src_port, dst_node, dst_port);
		q_hello_heard = true;
		q_remote = src_node;
		break;
	case QRTR_TYPE_NEW_SERVER:
	case QRTR_TYPE_DEL_SERVER:
		if (size >= 20) {
			uint32_t service = le32(c + 4), instance = le32(c + 8), node = le32(c + 12), port = le32(c + 16);
			unsigned i;

			say("QRTR < %s: service %u (%#x) instance %u (version %u, instance %u) node %u port %u\n",
			    type == QRTR_TYPE_NEW_SERVER ? "NEW_SERVER" : "DEL_SERVER", service, service, instance, instance & 0xff,
			    instance >> 8, node, port);
			for (i = 0; i < q_nsrv; i++) {
				if (q_srv[i].service == service && q_srv[i].instance == instance && q_srv[i].node == node &&
				    q_srv[i].port == port) {
					break;
				}
			}
			if (i == q_nsrv && q_nsrv < sizeof(q_srv) / sizeof(q_srv[0])) {
				q_srv[q_nsrv].service = service;
				q_srv[q_nsrv].instance = instance;
				q_srv[q_nsrv].node = node;
				q_srv[q_nsrv].port = port;
				q_nsrv++;
			}
			if (i < q_nsrv) {
				q_srv[i].gone = type == QRTR_TYPE_DEL_SERVER;
			}
			svc_server(service, instance, node, port, type == QRTR_TYPE_DEL_SERVER);
		}
		break;
	case QRTR_TYPE_BYE:
	case QRTR_TYPE_DEL_CLIENT:
		say("QRTR < %s from node %u (client %u:%u)\n", type == QRTR_TYPE_BYE ? "BYE" : "DEL_CLIENT", src_node,
		    size >= 12 ? le32(c + 4) : 0, size >= 12 ? le32(c + 8) : 0);
		break;
	case QRTR_TYPE_RESUME_TX:
		break;
	case QRTR_TYPE_DATA:
		if (svc_packet(src_node, src_port, dst_port, c, size, confirm != 0)) {
			break;
		}
		if (dst_port == QRTR_OUR_PORT && g_level >= 11) {
			if (confirm) {
				q_resume_node = src_node;           /* (sent from the listen loop, not from inside the pump) */
				q_resume_port = src_port;
				q_resume_due++;
			}
			ssc_qmi(c, size);
			break;
		}
		say("QRTR < data from %u:%#x to %u:%#x, %u bytes: not ours, dropped\n", src_node, src_port, dst_node, dst_port,
		    size);
		break;
	default:
		say("QRTR < type %u from %u:%#x to %u:%#x, %u bytes%s: not ours, dropped\n", type, src_node, src_port, dst_node,
		    dst_port, size, confirm ? " (confirm asked)" : "");
		break;
	}
}

/* qrtr_hello_work: HELLO from our node's control port to the DSP's (its node, or 0xffffffff while unknown) */
static bool
qrtr_hello(struct gchan *ch)
{
	uint8_t pkt[52];
	uint32_t *w = (uint32_t *)pkt;

	bzero(pkt, sizeof(pkt));
	w[0] = 1;                               /* QRTR_PROTO_VER_1 */
	w[1] = QRTR_TYPE_HELLO;
	w[2] = QRTR_OUR_NODE;
	w[3] = QRTR_PORT_CTRL;
	w[4] = 0;                               /* confirm_rx */
	w[5] = 20;                              /* sizeof(struct qrtr_ctrl_pkt) */
	w[6] = q_remote;
	w[7] = QRTR_PORT_CTRL;
	w[8] = QRTR_TYPE_HELLO;                 /* pkt->cmd */
	if (!g_tx_data(ch, pkt, sizeof(pkt))) {
		return false;
	}
	q_hello_sent = true;
	say("QRTR > HELLO from node %u to node %#x\n", QRTR_OUR_NODE, q_remote);
	return true;
}

/*
 * ---- GPR on "adsp_apps" (level 10): the AudioReach APM's state, then PRM -------------------------------------------
 * The DT's gpr node: qcom,glink-channels "adsp_apps", qcom,domain GPR_DOMAIN_ID_ADSP (2); services q6apm (reg 1 =
 * GPR_APM_MODULE_IID) and q6prm (reg 2). apr.h struct gpr_hdr: word 0 = version 0 (4 bits) | header size 6 words
 * (4 bits) << 4 | packet size << 8; word 1 = dest domain | src domain << 8 (APPS 3); src port, dest port, token, opcode.
 * q6apm_get_apm_state: audioreach_alloc_apm_cmd_pkt(0, APM_CMD_GET_SPF_STATE) = header + struct apm_cmd_header (16
 * bytes, payload size 0), src port GPR_APM_MODULE_IID, dest port APM_MODULE_INSTANCE_ID; the answer
 * APM_CMD_RSP_GET_SPF_STATE carries the state in its first word (q6apm_callback; non-zero = ready). The first query is
 * sent again after 1 s if unanswered (data-a-live, same SoC: the first is often lost). q6prm only requests / releases
 * resources (clocks, LPR); "no change" = APM_CMD_GET_CFG to the PRM module for PARAM_ID_RSC_HW_CORE (q6prm's own
 * param, hw block 0): any answer (data or GPR_BASIC_RSP_RESULT with a status) shows PRM serving.
 */
#define GPR_DOMAIN_ADSP         2
#define GPR_DOMAIN_APPS         3
#define GPR_APM_IID             1
#define GPR_PRM_IID             2
#define GPR_BASIC_RSP_RESULT    0x02001005u
#define GPR_BASIC_EVT_ACCEPTED  0x02001006u
#define APM_CMD_GET_SPF_STATE   0x01001021u
#define APM_CMD_RSP_GET_SPF_STATE 0x02001007u
#define APM_CMD_GET_CFG         0x01001007u
#define APM_CMD_RSP_GET_CFG     0x02001000u
#define PARAM_ID_RSC_HW_CORE    0x08001032u

static uint32_t gpr_apm_answers, gpr_apm_state = ~0u, gpr_prm_answers, gpr_prm_opcode, gpr_prm_status = ~0u, gpr_packets;
/* the last packet, for the synchronous calls of the audio level (gpr_call) */
static volatile uint32_t gpr_rx_seq, gpr_rx_opcode, gpr_rx_w0, gpr_rx_w1;
/*
 * Level D: the WR_SHARED_MEM_EP's "buffer done" events (q6apm.c graph_callback: DATA_CMD_RSP_WR_SH_MEM_EP_DATA_BUFFER_DONE
 * (_V2) = {buf_addr_lsw, buf_addr_msw, mem_map_handle, status, ...}), kept in order for the feeding loop
 */
#define DATA_RSP_WR_DONE        0x05001000u
#define DATA_RSP_WR_DONE_V2     0x05001004u
static struct {
	uint32_t lsw, status;
} tone_done_ring[64];
static uint32_t tone_done_in, tone_done_out;
/* DPA2 (icedpa 0x20): the DP tone stream's GPR port (the next dynamic port after the speakers' 0x10000001) and its dones */
#define DPT_PORT                0x10000002u
static volatile uint32_t dpt_done_in, dpt_done_bad;
/*
 * 17r2: the RD_SHARED_MEM_EP's "buffer filled" answers (DATA_CMD_RSP_RD_SH_MEM_EP_DATA_BUFFER_V2 = 0x05001005).
 * SM8750/SM8850 SPF V2 sends a 56-byte payload without offset: {status, buf_addr_lsw, buf_addr_msw, mem_map_handle,
 * data_size, timestamp_lsw, timestamp_msw, flags, num_frames, ...}; older 60-byte Linux ABI inserts offset at +20.
 * The GPR token = the buffer index q6apm_read sent.
 */
#define DATA_RSP_RD_DONE_V2     0x05001005u
static struct {
	uint32_t token, status, lsw, msw, size, offset, frames, flags;
} mic_rd_ring[32];
static uint32_t mic_rd_in, mic_rd_out;
/*
 * P123-96: the microphone's own thread (0: none runs) does not touch GLINK: its packets go through the sound service's loop
 * (mic_ask), and an answer to one of them is taken here, by its token, before it can be mistaken for this thread's. gpr_waits:
 * this thread waits for an answer of its own. mic_left: the loop has gone before a recording's thread was done (mic_end).
 */
static volatile thread_t mic_thread;
static bool gpr_waits;
static volatile bool mic_left;
static bool mic_box_answer(uint32_t token, uint32_t opcode, uint32_t w0, uint32_t w1);
static int32_t mic_gpr(uint32_t src, uint32_t port, uint32_t opcode, const void *p, uint32_t len, uint32_t rsp);
static void mic_meanwhile(bool pump);
static bool mic_fault(uint32_t fsr);

static void
gpr_rx(const uint8_t *p, uint32_t len)
{
	uint32_t w0, hdr_words, pkt_size, src_port, dst_port, token, opcode, pl;
	const uint8_t *q;

	gpr_packets++;
	if (len < 24) {
		say("GPR < %u bytes: too short\n", len);
		return;
	}
	w0 = le32(p);
	hdr_words = (w0 >> 4) & 0xf;
	pkt_size = w0 >> 8;
	src_port = le32(p + 8);
	dst_port = le32(p + 12);
	token = le32(p + 16);
	opcode = le32(p + 20);
	if (hdr_words < 6 || pkt_size != len || hdr_words * 4 > len) {
		say("GPR < bad header %#x (%u words, %u bytes) in %u bytes\n", w0, hdr_words, pkt_size, len);
		return;
	}
	q = p + hdr_words * 4;
	pl = len - hdr_words * 4;
	if ((opcode == DATA_RSP_WR_DONE_V2 || opcode == DATA_RSP_WR_DONE) && pl >= 16 && dst_port == DPT_PORT) {
		dpt_done_in++;          /* DPA2: the DP stream's own buffers (its graph's port), never the speakers' count */
		if (le32(q + 12) != 0) {
			dpt_done_bad++;
		}
		chat("GPR < DP buffer done %#x status %#x (token %#x)\n", le32(q), le32(q + 12), token);
		return;
	}
	if ((opcode == DATA_RSP_WR_DONE_V2 || opcode == DATA_RSP_WR_DONE) && pl >= 16) {
		if (tone_done_in - tone_done_out < 64) {
			tone_done_ring[tone_done_in % 64].lsw = le32(q);
			tone_done_ring[tone_done_in % 64].status = le32(q + 12);
			tone_done_in++;
		}
		chat("GPR < buffer done %#x status %#x (token %#x)\n", le32(q), le32(q + 12), token);
		return;
	}
	if (opcode == DATA_RSP_RD_DONE_V2 && pl >= 40) {
		const bool has_off = (pl >= 60);
		const uint8_t *t = has_off ? q + 4 : q;
		if (mic_rd_in - mic_rd_out < 32) {
			mic_rd_ring[mic_rd_in % 32].token = token;
			mic_rd_ring[mic_rd_in % 32].status = le32(q);
			mic_rd_ring[mic_rd_in % 32].lsw = le32(q + 4);
			mic_rd_ring[mic_rd_in % 32].msw = le32(q + 8);
			mic_rd_ring[mic_rd_in % 32].size = le32(q + 16);
			mic_rd_ring[mic_rd_in % 32].offset = has_off ? le32(q + 20) : 0;
			mic_rd_ring[mic_rd_in % 32].flags = le32(t + 28);
			mic_rd_ring[mic_rd_in % 32].frames = le32(t + 32);
			mic_rd_in++;
		}
		chat("GPR < read done %#x status %#x size %u pl %u (token %#x)\n", le32(q + 4), le32(q), le32(q + 16), pl, token);
		return;
	}
	if (mic_box_answer(token, opcode, pl >= 4 ? le32(q) : 0, pl >= 8 ? le32(q + 4) : 0)) {
		return;
	}
	chat("GPR < opcode %#x from port %u (domain %u) to %u, token %u, %u payload bytes: %#x %#x %#x %#x\n", opcode,
	    src_port, p[5], dst_port, token, pl, pl >= 4 ? le32(q) : 0, pl >= 8 ? le32(q + 4) : 0, pl >= 12 ? le32(q + 8) : 0,
	    pl >= 16 ? le32(q + 12) : 0);
	gpr_rx_opcode = opcode;
	gpr_rx_w0 = pl >= 4 ? le32(q) : 0;
	gpr_rx_w1 = pl >= 8 ? le32(q + 4) : 0;
	gpr_rx_seq++;
	if (opcode == APM_CMD_RSP_GET_SPF_STATE && pl >= 4) {
		gpr_apm_answers++;
		gpr_apm_state = le32(q);
		say("GPR: THE APM ANSWERS: SPF state %u (%s)\n", gpr_apm_state, gpr_apm_state ? "ready" : "not ready");
	} else if (src_port == GPR_PRM_IID || dst_port == GPR_PRM_IID) {
		gpr_prm_answers++;
		gpr_prm_opcode = opcode;
		if (opcode == GPR_BASIC_RSP_RESULT && pl >= 8) {
			gpr_prm_status = le32(q + 4);
		} else if (opcode == APM_CMD_RSP_GET_CFG && pl >= 4) {
			gpr_prm_status = le32(q);
		}
		say("GPR: THE PRM ANSWERS: opcode %#x, status %#x\n", opcode, gpr_prm_status);
	}
}

/* one GPR packet: the header, an apm_cmd_header (payload size `extra`), `extra` bytes; its size, 0: it does not fit */
#define GPR_PKT                 640u            /* (level D's stream GRAPH_OPEN: 24 + 16 + 512) */
static uint32_t
gpr_make(uint8_t *pkt, uint32_t src_port, uint32_t dst_port, uint32_t opcode, const void *extra, uint32_t extra_len)
{
	uint32_t *w = (uint32_t *)pkt, size = 24 + 16 + extra_len;

	if (size > GPR_PKT) {
		return 0;
	}
	bzero(pkt, GPR_PKT);
	w[0] = 0 | 6u << 4 | size << 8;
	w[1] = GPR_DOMAIN_ADSP | GPR_DOMAIN_APPS << 8;
	w[2] = src_port;
	w[3] = dst_port;
	w[4] = 0;                       /* token */
	w[5] = opcode;
	w[9] = extra_len;               /* apm_cmd_header.payload_size (address and map handle 0: in band) */
	if (extra_len != 0) {
		memcpy(pkt + 40, extra, extra_len);
	}
	return size;
}

static bool
gpr_send(struct gchan *ch, uint32_t src_port, uint32_t dst_port, uint32_t opcode, const void *extra, uint32_t extra_len)
{
	uint8_t pkt[GPR_PKT];
	uint32_t size = gpr_make(pkt, src_port, dst_port, opcode, extra, extra_len);

	if (size == 0 || !g_tx_data(ch, pkt, size)) {
		return false;
	}
	chat("GPR > opcode %#x from port %#x to %#x, %u bytes\n", opcode, src_port, dst_port, size);
	return true;
}

static bool
gpr_apm_query(struct gchan *ch)
{
	return gpr_send(ch, GPR_APM_IID, GPR_APM_IID, APM_CMD_GET_SPF_STATE, NULL, 0);
}

static bool
gpr_prm_query(struct gchan *ch)
{
	uint32_t param[5] = { GPR_PRM_IID, PARAM_ID_RSC_HW_CORE, 4, 0, 0 };    /* apm_module_param_data + hw block 0 */

	return gpr_send(ch, GPR_PRM_IID, GPR_PRM_IID, APM_CMD_GET_CFG, param, sizeof(param));
}

/*
 * ---- Sensors over the SNS client service (level 11) -------------------------------------------------------------
 * QMI service 400 (0x190, QMI_SERVICE_SSC) at the DSP's node 5, port from its NEW_SERVER (19 in ipad16j). Our QRTR
 * client port QRTR_OUR_PORT (an ephemeral port as af_qrtr.c's first, 0x4000 on). QMI over QRTR (qmi_interface.c):
 * 7-byte header {u8 type (0 request, 2 response, 4 indication), u16 txn, u16 msg id, u16 length} + TLVs {u8 type,
 * u16 length, value}. The SSC messages, as libqmi encodes them (read from Fedora's libqmi-glib: qmi_client_ssc_control
 * builds message 0x20 with TLV 0x01 = u16 length + bytes and TLV 0x10 = u8 report type; indications 0x21 (small) /
 * 0x22 (large) carry TLV 0x01 = u64 client id, TLV 0x02 = u16 length + bytes). The bytes are protobuf messages
 * (interface facts from libssc's .proto files, field numbers only -- no libssc code, it is GPL-3.0):
 *   SscClientRequest {1 uid {1 fixed64 low, 2 fixed64 high}, 2 fixed32 msg_id, 3 config {1 processor = 1 (APPS),
 *   2 suspend_mode = 0}, 4 request {2 bytes msg}}; SscClientResponse {1 uid, 2 repeated {1 fixed32 msg_id,
 *   2 fixed64 timestamp (19.2 MHz), 3 bytes msg}}. SUID sensor uid 0xabab...ab both halves; msg 512 = SUID request
 *   {1 string data_type, 2 bool enable_updates = 0, 3 bool only_default_values = 1}, answered by 768 {1 data_type,
 *   2 repeated uid}; 513 = enable continuous {1 float sample_rate} (answer 768 = config), 10 = disable, 1025 =
 *   measurement; accel {1 repeated float acceleration m/s^2 [x, y, z], 2 int32 accuracy}.
 * Steps: SUID for "accel" and "ambient_light", accel enabled at 10 Hz, samples for 5 s, disabled, our
 * port closed (DEL_CLIENT, as qrtr_port_remove). RESUME_TX sent for every packet that asks (confirm_rx).
 */
#define QRTR_TYPE_RESUME_TX_    7
#define QMI_REQUEST             0
#define QMI_RESPONSE            2
#define QMI_INDICATION          4
#define SSC_QMI_SERVICE         400
#define SSC_MSG_CONTROL         0x20
#define SSC_IND_SMALL           0x21
#define SSC_IND_LARGE           0x22
#define SSC_SUID_UID            0xababababababababull
#define SSC_REQ_SUID            512
#define SSC_REQ_ENABLE          513
#define SSC_REQ_ON_CHANGE       514             /* enable, reports on change: no body (the light sensor, icelux=1) */
#define SSC_REQ_DISABLE         10
#define SSC_RSP_SUID            768
#define SSC_MEASUREMENT         1025

static struct gchan *s_ch;
static uint32_t s_port, s_txn = 1, s_responses, s_results_bad, s_indications, s_samples, s_suids;
/*
 * 28a: the accelerometer for iOS's orientation -- read only, in mm/s2 as the SNS sample (x / y / z of the Pad's
 * sensor frame), _seq the count of samples so far (0: none yet). A userland daemon polls them.
 */
static int ice_ax, ice_ay, ice_az, ice_aseq;
SYSCTL_INT(_kern, OID_AUTO, iceaccel_x, CTLFLAG_RD | CTLFLAG_LOCKED, &ice_ax, 0, "iceland accel x, mm/s2");
SYSCTL_INT(_kern, OID_AUTO, iceaccel_y, CTLFLAG_RD | CTLFLAG_LOCKED, &ice_ay, 0, "iceland accel y, mm/s2");
SYSCTL_INT(_kern, OID_AUTO, iceaccel_z, CTLFLAG_RD | CTLFLAG_LOCKED, &ice_az, 0, "iceland accel z, mm/s2");
SYSCTL_INT(_kern, OID_AUTO, iceaccel_seq, CTLFLAG_RD | CTLFLAG_LOCKED, &ice_aseq, 0, "iceland accel samples");
static uint64_t s_accel_low, s_accel_high, s_light_low, s_light_high;
static bool s_accel, s_light, s_enabled_ack;
/*
 * The ambient light for macOS's brightness (boot-arg icelux=1 with icedsp=11; off by default) -- read only. The light
 * sensor (STK36C01 behind the sensor hub, data type "ambient_light") reports on change: enabled with message 514 and
 * no body, measurements as the accelerometer's 1025 with {1 repeated float intensity (lux first), 2 int32 accuracy}
 * (interface facts from libssc's ssc-sensor-light.proto and its message numbers; no libssc code, it is GPL-3.0).
 * kern.icelux is the latest sample in milli-lux, kern.icelux_acc its accuracy (0-3), kern.icelux_seq the count of
 * samples so far (0: none yet). A userland daemon polls them.
 */
static int ice_lux, ice_lux_acc, ice_lux_seq;
SYSCTL_INT(_kern, OID_AUTO, icelux, CTLFLAG_RD | CTLFLAG_LOCKED, &ice_lux, 0, "iceland ambient light, milli-lux");
SYSCTL_INT(_kern, OID_AUTO, icelux_acc, CTLFLAG_RD | CTLFLAG_LOCKED, &ice_lux_acc, 0, "iceland ambient light accuracy");
SYSCTL_INT(_kern, OID_AUTO, icelux_seq, CTLFLAG_RD | CTLFLAG_LOCKED, &ice_lux_seq, 0, "iceland ambient light samples");
static uint32_t s_light_samples;
static bool s_light_on, s_light_ack;

/* the service's sensors client (hakios_iceland_sensors.c, icesns=) publishes through the same sysctls */
void
iceadsp_sns_accel(int x, int y, int z)
{
	ice_ax = x;
	ice_ay = y;
	ice_az = z;
	ice_aseq++;
}

extern void hakios_iceland_backlight_lux(int mlux, int accuracy);       /* hakios_iceland_backlight.c: icebl_auto=1 */

void
iceadsp_sns_lux(int mlux, int accuracy)
{
	hakios_iceland_backlight_lux(mlux, accuracy);   /* (returns at once unless the backlight follows the light) */
	ice_lux = mlux;
	ice_lux_acc = accuracy;
	ice_lux_seq++;
}

int
iceadsp_sns_test_read(int what)
{
	return what == 0 ? ice_az : ice_lux;
}

static uint8_t *
pb_varint(uint8_t *o, uint64_t v)
{
	do {
		*o++ = (uint8_t)((v & 0x7f) | (v > 0x7f ? 0x80 : 0));
		v >>= 7;
	} while (v != 0);
	return o;
}

static uint8_t *
pb_fixed(uint8_t *o, uint64_t v, unsigned bytes)
{
	for (unsigned i = 0; i < bytes; i++) {
		*o++ = (uint8_t)(v >> (8 * i));
	}
	return o;
}

/* one protobuf field: *field, *wire, the value (varint / fixed) or the bytes; NULL at the end or on an error */
static const uint8_t *
pb_next(const uint8_t *p, const uint8_t *end, uint32_t *field, uint32_t *wire, uint64_t *v, const uint8_t **b,
    uint32_t *blen)
{
	uint64_t key = 0, x = 0;
	unsigned s = 0;

	if (p >= end) {
		return NULL;
	}
	while (p < end && s < 64) {
		key |= (uint64_t)(*p & 0x7f) << s;
		s += 7;
		if (!(*p++ & 0x80)) {
			break;
		}
	}
	*field = (uint32_t)(key >> 3);
	*wire = (uint32_t)(key & 7);
	switch (*wire) {
	case 0:
		for (s = 0; p < end && s < 64;) {
			x |= (uint64_t)(*p & 0x7f) << s;
			s += 7;
			if (!(*p++ & 0x80)) {
				break;
			}
		}
		*v = x;
		return p;
	case 1:
	case 5: {
		unsigned n = *wire == 1 ? 8 : 4;

		if ((uint64_t)(end - p) < n) {
			return NULL;
		}
		for (unsigned i = 0; i < n; i++) {
			x |= (uint64_t)p[i] << (8 * i);
		}
		*v = x;
		return p + n;
	}
	case 2:
		for (s = 0; p < end && s < 64;) {
			x |= (uint64_t)(*p & 0x7f) << s;
			s += 7;
			if (!(*p++ & 0x80)) {
				break;
			}
		}
		if (x > (uint64_t)(end - p)) {
			return NULL;
		}
		*b = p;
		*blen = (uint32_t)x;
		return p + x;
	default:
		return NULL;
	}
}

/* a float's bits as milli-units, without the FPU's float formatting (printf has no %f here) */
static int32_t
milli(uint32_t bits)
{
	int exp = (int)((bits >> 23) & 0xff) - 127, sign = (bits >> 31) ? -1 : 1;
	uint64_t mant = (bits & 0x7fffff) | 0x800000, m;

	if (((bits >> 23) & 0xff) == 0 || exp < -20) {
		return 0;
	}
	if (exp > 20) {
		return sign * 2000000000;
	}
	m = mant * 1000;
	m = exp >= 23 ? m << (exp - 23) : m >> (23 - exp);
	return sign * (int32_t)m;
}

static bool
qrtr_send(uint32_t type, uint32_t src_port, uint32_t dst_node, uint32_t dst_port, const void *data, uint32_t len)
{
	uint8_t pkt[320];
	uint32_t *w = (uint32_t *)pkt;
	struct gchan *ch = q_ch != NULL ? q_ch : s_ch;

	if (ch == NULL || 32 + len > sizeof(pkt)) {
		return false;
	}
	bzero(pkt, sizeof(pkt));
	w[0] = 1;
	w[1] = type;
	w[2] = QRTR_OUR_NODE;
	w[3] = src_port;
	w[4] = 0;
	w[5] = len;
	w[6] = dst_node;
	w[7] = dst_port;
	memcpy(pkt + 32, data, len);
	return g_tx_data(ch, pkt, 32 + ((len + 3) & ~3u));
}

/* one SscClientRequest in a QMI SSC control request (report type large, as libssc) */
static bool
ssc_request(uint64_t low, uint64_t high, uint32_t msg_id, const uint8_t *msg, uint32_t msg_len, const char *what)
{
	uint8_t pb[160], qmi[220], *o = pb, *q;
	uint32_t pb_len, qmi_len;

	*o++ = 0x0a; *o++ = 18;                                         /* 1 uid */
	*o++ = 0x09; o = pb_fixed(o, low, 8);
	*o++ = 0x11; o = pb_fixed(o, high, 8);
	*o++ = 0x15; o = pb_fixed(o, msg_id, 4);                        /* 2 msg_id */
	*o++ = 0x1a; *o++ = 4; *o++ = 0x08; *o++ = 1; *o++ = 0x10; *o++ = 0;   /* 3 config: APPS, wakeup */
	*o++ = 0x22;                                                    /* 4 request */
	if (msg_len != 0) {
		o = pb_varint(o, 2 + msg_len);
		*o++ = 0x12;
		o = pb_varint(o, msg_len);
		memcpy(o, msg, msg_len);
		o += msg_len;
	} else {
		*o++ = 0;
	}
	pb_len = (uint32_t)(o - pb);
	q = qmi;
	*q++ = QMI_REQUEST;
	q = pb_fixed(q, s_txn, 2);
	q = pb_fixed(q, SSC_MSG_CONTROL, 2);
	qmi_len = 3 + 2 + pb_len + 3 + 1;
	q = pb_fixed(q, qmi_len, 2);
	*q++ = 0x01; q = pb_fixed(q, 2 + pb_len, 2); q = pb_fixed(q, pb_len, 2);
	memcpy(q, pb, pb_len);
	q += pb_len;
	*q++ = 0x10; q = pb_fixed(q, 1, 2); *q++ = 1;                  /* report type large */
	if (!qrtr_send(QRTR_TYPE_DATA, QRTR_OUR_PORT, q_remote, s_port, qmi, (uint32_t)(q - qmi))) {
		say("SNS: %s not sent\n", what);
		return false;
	}
	say("SNS > %s (txn %u, msg %u, %u protobuf bytes)\n", what, s_txn, msg_id, pb_len);
	s_txn++;
	return true;
}

static bool
ssc_suid(const char *data_type)
{
	uint8_t m[48], *o = m;
	uint32_t n = (uint32_t)strlen(data_type);

	*o++ = 0x0a; *o++ = (uint8_t)n;
	memcpy(o, data_type, n);
	o += n;
	*o++ = 0x10; *o++ = 0;                  /* enable_updates false */
	*o++ = 0x18; *o++ = 1;                  /* only_default_values true */
	return ssc_request(SSC_SUID_UID, SSC_SUID_UID, SSC_REQ_SUID, m, (uint32_t)(o - m), data_type);
}

/* one SscClientResponse body */
static void
ssc_body(uint64_t low, uint64_t high, uint32_t msg_id, uint64_t ts, const uint8_t *m, uint32_t len)
{
	const uint8_t *p = m, *end = m + len, *b = NULL;
	uint32_t f, w, bl = 0;
	uint64_t v = 0;

	if (low == SSC_SUID_UID && high == SSC_SUID_UID && msg_id == SSC_RSP_SUID) {
		char type[24] = { 0 };
		uint64_t ul = 0, uh = 0;
		unsigned uids = 0;

		while ((p = pb_next(p, end, &f, &w, &v, &b, &bl)) != NULL) {
			if (f == 1 && w == 2) {
				memcpy(type, b, LESSER(bl, sizeof(type) - 1));
			} else if (f == 2 && w == 2) {
				const uint8_t *r = b, *re = b + bl, *bb;
				uint32_t ff, ww, bbl;
				uint64_t vv;

				while ((r = pb_next(r, re, &ff, &ww, &vv, &bb, &bbl)) != NULL) {
					if (ff == 1) {
						ul = uids == 0 ? vv : ul;
					} else if (ff == 2) {
						uh = uids == 0 ? vv : uh;
					}
				}
				uids++;
			}
		}
		s_suids++;
		say("SNS < SUID for \"%s\": %u sensor(s)%s, uid %016llx %016llx\n", type, uids, uids ? "" : " -- NONE", uh, ul);
		if (uids && strcmp(type, "accel") == 0) {
			s_accel = true; s_accel_low = ul; s_accel_high = uh;
		} else if (uids && strcmp(type, "ambient_light") == 0) {
			s_light = true; s_light_low = ul; s_light_high = uh;
		}
		return;
	}
	if (s_accel && low == s_accel_low && high == s_accel_high && msg_id == SSC_MEASUREMENT) {
		uint32_t axis[3] = { 0, 0, 0 }, n = 0, accuracy = 0;

		while ((p = pb_next(p, end, &f, &w, &v, &b, &bl)) != NULL) {
			if (f == 1 && w == 5 && n < 3) {
				axis[n++] = (uint32_t)v;
			} else if (f == 1 && w == 2) {                  /* (packed) */
				for (uint32_t i = 0; i + 4 <= bl && n < 3; i += 4) {
					axis[n++] = le32(b + i);
				}
			} else if (f == 2 && w == 0) {
				accuracy = (uint32_t)v;
			}
		}
		s_samples++;
		/* 28a: the latest sample for userland (sysctl kern.iceaccel_x / _y / _z in mm/s2, _seq counts them) */
		ice_ax = milli(axis[0]);
		ice_ay = milli(axis[1]);
		ice_az = milli(axis[2]);
		ice_aseq = (int)s_samples;
		if (s_samples <= 60) {
			int32_t x = milli(axis[0]), y = milli(axis[1]), z = milli(axis[2]);

			say("SNS < ACCEL %u: x %d.%03d y %d.%03d z %d.%03d m/s2 (accuracy %u, t %llu)\n", s_samples,
			    x / 1000, (x < 0 ? -x : x) % 1000, y / 1000, (y < 0 ? -y : y) % 1000, z / 1000, (z < 0 ? -z : z) % 1000,
			    accuracy, ts);
		}
		return;
	}
	if (s_accel && low == s_accel_low && high == s_accel_high && msg_id == SSC_RSP_SUID) {
		uint32_t rate = 0;

		while ((p = pb_next(p, end, &f, &w, &v, &b, &bl)) != NULL) {
			if (f == 1 && w == 5) {
				rate = (uint32_t)v;
			}
		}
		s_enabled_ack = true;
		say("SNS < accel config: sample rate %d.%03d Hz\n", milli(rate) / 1000, milli(rate) % 1000);
		return;
	}
	if (s_light && low == s_light_low && high == s_light_high && msg_id == SSC_MEASUREMENT) {
		uint32_t lux[2] = { 0, 0 }, n = 0, accuracy = 0;
		int32_t mlux;

		while ((p = pb_next(p, end, &f, &w, &v, &b, &bl)) != NULL) {
			if (f == 1 && w == 5 && n < 2) {
				lux[n++] = (uint32_t)v;
			} else if (f == 1 && w == 2) {                  /* (packed) */
				for (uint32_t i = 0; i + 4 <= bl && n < 2; i += 4) {
					lux[n++] = le32(b + i);
				}
			} else if (f == 2 && w == 0) {
				accuracy = (uint32_t)v;
			}
		}
		if (n == 0) {
			say("SNS < LIGHT: a measurement of %u bytes without an intensity: not taken\n", len);
			return;
		}
		mlux = milli(lux[0]);
		s_light_samples++;
		ice_lux = mlux < 0 ? 0 : mlux;
		ice_lux_acc = (int)accuracy;
		ice_lux_seq = (int)s_light_samples;
		if (s_light_samples <= 20) {
			say("SNS < LIGHT %u: %d.%03d lux (raw %d.%03d, accuracy %u, t %llu)\n", s_light_samples, ice_lux / 1000,
			    ice_lux % 1000, milli(lux[1]) / 1000, (milli(lux[1]) < 0 ? -milli(lux[1]) : milli(lux[1])) % 1000,
			    accuracy, ts);
		}
		return;
	}
	if (s_light && low == s_light_low && high == s_light_high && msg_id == SSC_RSP_SUID) {
		s_light_ack = true;
		say("SNS < light config answered (%u bytes)\n", len);
		return;
	}
	say("SNS < msg %u for %016llx %016llx, %u bytes\n", msg_id, high, low, len);
}

/* a QMI packet from the SNS service: the control response, or an indication with an SscClientResponse */
static void
ssc_qmi(const uint8_t *p, uint32_t len)
{
	uint32_t type, txn, msg, mlen, at;
	const uint8_t *data = NULL;
	uint32_t data_len = 0, result = ~0u, error = ~0u;

	if (len < 7) {
		return;
	}
	type = p[0];
	txn = le16(p + 1);
	msg = le16(p + 3);
	mlen = le16(p + 5);
	if (mlen > len - 7) {
		say("SNS < QMI length %u in %u bytes\n", mlen, len);
		return;
	}
	for (at = 7; at + 3 <= 7 + mlen;) {
		uint32_t t = p[at], l = le16(p + at + 1);

		if (at + 3 + l > 7 + mlen) {
			break;
		}
		if (t == 0x02 && type == QMI_RESPONSE && l >= 4) {
			result = le16(p + at + 3);
			error = le16(p + at + 5);
		} else if (t == 0x02 && type == QMI_INDICATION && l >= 2) {
			data_len = LESSER(le16(p + at + 3), l - 2);
			data = p + at + 5;
		}
		at += 3 + l;
	}
	if (type == QMI_RESPONSE) {
		s_responses++;
		s_results_bad += result != 0;
		say("SNS < response txn %u msg %#x: result %u error %u\n", txn, msg, result, error);
		return;
	}
	if (type != QMI_INDICATION || (msg != SSC_IND_SMALL && msg != SSC_IND_LARGE) || data == NULL) {
		say("SNS < QMI type %u msg %#x, %u bytes: not taken\n", type, msg, mlen);
		return;
	}
	s_indications++;
	{
		const uint8_t *q = data, *end = data + data_len, *b = NULL;
		uint32_t f, w, bl = 0;
		uint64_t v = 0, low = 0, high = 0;

		while ((q = pb_next(q, end, &f, &w, &v, &b, &bl)) != NULL) {
			if (f == 1 && w == 2) {
				const uint8_t *r = b, *re = b + bl, *bb;
				uint32_t ff, ww, bbl;
				uint64_t vv;

				while ((r = pb_next(r, re, &ff, &ww, &vv, &bb, &bbl)) != NULL) {
					if (ff == 1) {
						low = vv;
					} else if (ff == 2) {
						high = vv;
					}
				}
			} else if (f == 2 && w == 2) {
				const uint8_t *r = b, *re = b + bl, *bb = NULL, *m = NULL;
				uint32_t ff, ww, bbl = 0, ml = 0, mid = 0;
				uint64_t vv = 0, ts = 0;

				while ((r = pb_next(r, re, &ff, &ww, &vv, &bb, &bbl)) != NULL) {
					if (ff == 1) {
						mid = (uint32_t)vv;
					} else if (ff == 2) {
						ts = vv;
					} else if (ff == 3 && ww == 2) {
						m = bb;
						ml = bbl;
					}
				}
				if (m != NULL || ml == 0) {
					ssc_body(low, high, mid, ts, m ? m : b, ml);
				}
			}
		}
	}
}

/* af_qrtr.c qrtr_send_resume_tx: a packet that asked for it is confirmed from our port */
static void
qrtr_resume(uint32_t node, uint32_t port)
{
	uint32_t pkt[5] = { QRTR_TYPE_RESUME_TX_, QRTR_OUR_NODE, QRTR_OUR_PORT, 0, 0 };

	(void)qrtr_send(QRTR_TYPE_RESUME_TX_, QRTR_OUR_PORT, node, port, pkt, sizeof(pkt));
}

/*
 * Boot-arg icelux_test=1 (without icedsp; QEMU has no DSP): the light's receive path with no hardware. Two made-up
 * QMI indications (0x22: client id, then an SscClientResponse for a made-up light sensor uid with one measurement
 * each: 6.5 lux as two plain floats and accuracy 3, then 1234.5 lux as a packed pair) go through ssc_qmi() as the
 * DSP's would; kern.icelux must read 6500 and then 1234500. Nothing is sent and no register is touched; the state
 * is put back afterwards (icelux_test=2 leaves the last value in the sysctls, for a daemon's test).
 */
static uint32_t
lux_test_packet(uint8_t *q0, uint32_t bits, bool packed)
{
	uint8_t msg[24], body[48], pb[80], *o = msg, *q = q0;
	uint32_t msg_len, body_len, pb_len;

	if (packed) {
		*o++ = 0x0a; *o++ = 8; o = pb_fixed(o, bits, 4); o = pb_fixed(o, 0x42c80000, 4);   /* (raw 100.0) */
	} else {
		*o++ = 0x0d; o = pb_fixed(o, bits, 4);
		*o++ = 0x0d; o = pb_fixed(o, 0x42c80000, 4);
		*o++ = 0x10; *o++ = 3;
	}
	msg_len = (uint32_t)(o - msg);
	o = body;
	*o++ = 0x0d; o = pb_fixed(o, SSC_MEASUREMENT, 4);
	*o++ = 0x11; o = pb_fixed(o, 19200000, 8);
	*o++ = 0x1a; *o++ = (uint8_t)msg_len;
	memcpy(o, msg, msg_len);
	body_len = (uint32_t)(o - body) + msg_len;
	o = pb;
	*o++ = 0x0a; *o++ = 18;
	*o++ = 0x09; o = pb_fixed(o, 0x1111222233334444ull, 8);
	*o++ = 0x11; o = pb_fixed(o, 0x5555666677778888ull, 8);
	*o++ = 0x12; *o++ = (uint8_t)body_len;
	memcpy(o, body, body_len);
	pb_len = (uint32_t)(o - pb) + body_len;
	*q++ = QMI_INDICATION;
	q = pb_fixed(q, 0, 2);
	q = pb_fixed(q, SSC_IND_LARGE, 2);
	q = pb_fixed(q, 3 + 8 + 3 + 2 + pb_len, 2);
	*q++ = 0x01; q = pb_fixed(q, 8, 2); q = pb_fixed(q, 1, 8);
	*q++ = 0x02; q = pb_fixed(q, 2 + pb_len, 2); q = pb_fixed(q, pb_len, 2);
	memcpy(q, pb, pb_len);
	return (uint32_t)(q - q0) + pb_len;
}

static void
lux_selftest(uint32_t mode)
{
	uint8_t qmi[160];
	uint32_t n;
	int first, second, acc1, seq2;

	s_light = true;
	s_light_low = 0x1111222233334444ull;
	s_light_high = 0x5555666677778888ull;
	n = lux_test_packet(qmi, 0x40d00000, false);            /* 6.5 */
	ssc_qmi(qmi, n);
	first = ice_lux;
	acc1 = ice_lux_acc;
	n = lux_test_packet(qmi, 0x449a5000, true);             /* 1234.5 */
	ssc_qmi(qmi, n);
	second = ice_lux;
	seq2 = ice_lux_seq;
	say("lux: selftest %s: %d and %d milli-lux (wanted 6500 and 1234500), accuracy %d (3), %d samples (2)%s\n",
	    first == 6500 && second == 1234500 && acc1 == 3 && seq2 == 2 ? "PASS" : "FAIL", first, second, acc1, seq2,
	    mode >= 2 ? "; the last value stays in kern.icelux" : "");
	s_light = false;
	s_light_low = s_light_high = 0;
	s_light_samples = 0;
	s_indications = 0;
	if (mode < 2) {
		ice_lux = ice_lux_acc = ice_lux_seq = 0;
	}
}

/*
 * ---- Audio level C1 (boot-arg iceaudio=1, with icedsp >= 10): the speakers' back end alone, running silence --------
 * As Linux for PRIMARY_TDM_RX_0 (q6apm-lpass-dais dai 18 + sc8280xp_tdm_hw_params + q6prm), every value from the Pad's
 * DT and topology (audio/topology/OnePlus-Pad4.m4, subgraph-device-tdm-playback.m4, module_tdm.m4):
 *   1. pins i2s0_default (TLMM gpio122 i2s0_sck 2 mA, gpio123 i2s0_data0 6 mA, gpio124 i2s0_data1 6 mA, gpio125
 *      i2s0_ws 2 mA; function 1 each (pinctrl-kaanapali.c PINGROUP), bias disabled; none in gpio-reserved-ranges);
 *   2. the bit clock: q6prm_request_lpass_clock(Q6PRM_LPASS_CLK_ID_PRI_TDM_IBIT 0x200, COUPLE_NO 1, root 0,
 *      snd_soc_tdm_params_to_bclk = 48000 x 32 x 8 = 12288000);
 *   3. APM_CMD_GRAPH_OPEN of the back end's graph as audioreach_alloc_graph_pkt: sub-graph 0x4006 (perf mode low
 *      latency, direction TX, scenario playback), container 0x4006 (capability GC, graph position stream, stack 8192,
 *      domain ADSP), modules MFC 0x07001015 iid 0x6062 (1 in / 1 out), DATA_LOGGING 0x0700101A iid 0x6060 (1/1),
 *      TDM_SINK 0x0700100E iid 0x6061 (1/0); connections MFC:1 -> LOG:2, LOG:1 -> TDM:2;
 *   4. media formats as audioreach_set_media_format, in the container's order: MFC output 48 kHz / 32 bit / 8 ch
 *      (FL FR FC LFE LS RS LB RB); LOG: module enable, then log code 0x19ab, tap point 1, mode 0; TDM:
 *      PARAM_ID_TDM_INTF_CFG {LPAIF 0, PRIMARY 0, sync internal, data out, slot mask 0xff, 8 slots, 32 bit, long
 *      sync, no inversion, delay 1} + HW_EP_MF {48000, 32, 8, fixed point} + frame size factor 1;
 *   5. GRAPH_PREPARE, GRAPH_START; held 3 s while the clock and frame-sync pads are sampled;
 *   6. GRAPH_STOP, GRAPH_CLOSE, the clock released, the pins given back as found.
 * Nothing feeds the MFC: the TDM sink sends zeros. The amplifiers are not touched (level B left them powered down,
 * muted). Checked against the m4-expanded topology (device24: SG 0x4006 perf 0x2 dir 0x1 sid 0x1; container 0x4006
 * capability 0x0B001001 stack 8192 pos 0x1 domain 0x2; MFC 24674, LOG 0x6060 code 0x19ab tap 1, TDM 24673).
 */
/*
 * w4-audio round 6 (16 Nov): the back end's channel map. Tablet run w4-audio-r5c-stock-1 read the top pair's status
 * 0x11 as 0xe89 / 0xea1 / 0x4ec1 while it played (amplifier engaged, then follower and boost mode) and the other four
 * as 0x899 with 0x12 = 0x4709 throughout (clocks and PLL up, low power and low noise mode, amplifier NOT engaged): their
 * slots carried zeros. The map above (FL FR FC LFE LS RS LB RB) is audioreach_set_default_channel_mapping(8), which
 * Linux's q6apm-lpass-dais hw_params sets first -- but the board's prepare then replaces it (sc8280xp.c
 * oneplus_iceland_tdm_channels_mapping, snd_soc_dai_set_channel_map: FL FR FL FR FL FR FL FR, "stereo spread as left =
 * slots 0/2/4 (top, bottom, middle left) and right = slots 1/3/5 (stock tfa98xx container)"), before the media format
 * goes to the MFC. With the default map the MFC puts a stereo stream on slots 0 and 1 only: the amplifiers' TDM
 * registers (0x21) give TopLeft / TopRight slots 0 / 1, the bottom pair 2 / 3, the middle pair 4 / 5. Now Linux's map:
 * all six play, each at the level the top pair had (the same samples; no register changes).
 */
#define AU_SG                   0x4006u
#define AU_CONT                 0x4006u
#define AU_IID_LOG              0x6060u
#define AU_IID_TDM              0x6061u
#define AU_IID_MFC              0x6062u
#define AU_MOD_MFC              0x07001015u
#define AU_MOD_LOG              0x0700101Au
#define AU_MOD_TDM              0x0700100Eu
#define APM_IID                 1u
#define APM_CMD_GRAPH_OPEN_     0x01001000u
#define APM_CMD_GRAPH_PREPARE_  0x01001001u
#define APM_CMD_GRAPH_START_    0x01001002u
#define APM_CMD_GRAPH_STOP_     0x01001003u
#define APM_CMD_GRAPH_CLOSE_    0x01001004u
#define APM_CMD_SET_CFG_        0x01001006u
#define PRM_REQUEST_HW_RSC      0x0100100Fu
#define PRM_RSP_REQUEST_HW_RSC  0x02001002u
#define PRM_RELEASE_HW_RSC      0x01001010u
#define PRM_RSP_RELEASE_HW_RSC  0x02001003u
#define PARAM_ID_RSC_AUDIO_HW_CLK 0x0800102Cu
#define CLK_PRI_TDM_IBIT        0x200u
#define TDM_BCLK_HZ             12288000u
#define AU_PERF_LOW_LATENCY     2u
#define AU_CONT_TYPE_GC         0x0B001001u
static const unsigned au_pins_n[4] = { 122, 123, 124, 125 };
static const unsigned au_pin_ma[4] = { 2, 6, 6, 2 };

/* one APM / PRM command and its answer (opcode `rsp`, or GPR_BASIC_RSP_RESULT for `opcode`): the status, or -1 */
static int32_t
gpr_call2(struct gchan *ch, uint32_t src, uint32_t port, uint32_t opcode, const void *p, uint32_t len, uint32_t rsp,
    const char *what)
{
	uint32_t seq = gpr_rx_seq;
	uint64_t t0 = now_us();

	if (current_thread() == mic_thread) {
		return mic_gpr(src, port, opcode, p, len, rsp);        /* P123-96 */
	}
	gpr_waits = true;
	/* P123-60: a DSP that has crashed is sent nothing and not waited for: each of these took 2 to 3 s until then */
	if (!dsp_fatal() && !gpr_send(ch, src, port, opcode, p, len)) {
		say("audio: %s: not sent\n", what);
		gpr_waits = false;
		return -1;
	}
	while (now_us() - t0 < 2000000ull && !g_broken && !dsp_fatal()) {
		g_pump();
		mic_meanwhile(false);
		if (gpr_rx_seq != seq) {
			seq = gpr_rx_seq;
			if (gpr_rx_opcode == rsp || (gpr_rx_opcode == GPR_BASIC_RSP_RESULT && gpr_rx_w0 == opcode)) {
				int32_t status = (int32_t)gpr_rx_w1;

				/* (while the service runs only a monitor's stream asks here, about 20 times a sound) */
				say_if(status != 0 || ice_snd_live == 0, "audio: %s: %s (status %#x)\n", what, status == 0 ? "OK" :
				    "REFUSED", status);
				gpr_waits = false;
				return status;
			}
		}
		sleep_ms(1);
	}
	gpr_waits = false;
	say("audio: %s: NO ANSWER%s\n", what, dsp_fatal() ? ", the DSP has crashed" : " in 2 s");
	iceaud_heal_mark_lost();	/* A3: a GPR answer timeout (the wait stays 2 s) */
	return -1;
}

static int32_t
gpr_call(struct gchan *ch, uint32_t port, uint32_t opcode, const void *p, uint32_t len, uint32_t rsp, const char *what)
{
	return gpr_call2(ch, port, port, opcode, p, len, rsp, what);
}

static void
au_put(uint8_t **o, uint32_t v)
{
	pb_fixed(*o, v, 4);
	*o += 4;
}

static void
au_put16(uint8_t **o, uint16_t v)
{
	pb_fixed(*o, v, 2);
	*o += 2;
}

/* apm_module_param_data */
static void
au_param(uint8_t **o, uint32_t iid, uint32_t param_id, uint32_t size)
{
	au_put(o, iid);
	au_put(o, param_id);
	au_put(o, size);
	au_put(o, 0);
}

/*
 * audioreach_alloc_graph_pkt's payload for the one sub-graph / container / three modules (352 bytes); `fe_conn`
 * (level D, icetone=2, Linux's order): + the FE-BE connection the BE's graph carries in Linux (topology.c
 * audioreach_connect_sub_graphs puts it into the mixer's -- the back end's -- graph info: the stream's LOG 24582 output
 * port 1 -> the back end's MFC 0x6062 input port 2; audioreach_populate_graph lists it first): 368 bytes
 */
#define TONE_IID_LOG            24582u
static uint32_t
au_graph_open(uint8_t *b, bool fe_conn)
{
	uint8_t *o = b;

	/* sub-graph config: param data 16 + num 4 + apm_sub_graph_data 44 = 64 */
	au_param(&o, APM_IID, 0x08001001, 64 - 16);
	au_put(&o, 1);
	au_put(&o, AU_SG); au_put(&o, 3);
	au_put(&o, 0x0800100E); au_put(&o, 4); au_put(&o, AU_PERF_LOW_LATENCY);
	au_put(&o, 0x0800100F); au_put(&o, 4); au_put(&o, 1);          /* direction TX */
	au_put(&o, 0x08001010); au_put(&o, 4); au_put(&o, 1);          /* scenario: playback */
	/* container config: 16 + 4 + apm_container_obj 60 = 80 */
	au_param(&o, APM_IID, 0x08001000, 80 - 16);
	au_put(&o, 1);
	au_put(&o, AU_CONT); au_put(&o, 4);
	au_put(&o, 0x08001011); au_put(&o, 8); au_put(&o, 1); au_put(&o, AU_CONT_TYPE_GC);
	au_put(&o, 0x08001012); au_put(&o, 4); au_put(&o, 1);                          /* graph position: stream */
	au_put(&o, 0x08001013); au_put(&o, 4); au_put(&o, 8192);                       /* stack size */
	au_put(&o, 0x08001014); au_put(&o, 4); au_put(&o, 2);                          /* processor domain: ADSP */
	/* module list: sizeof(apm_module_list_params) 20 + apm_mod_list_obj 12 + 3 x 8 = 56 */
	au_param(&o, APM_IID, 0x08001002, 56 - 16);
	au_put(&o, 1);
	au_put(&o, AU_SG); au_put(&o, AU_CONT); au_put(&o, 3);
	au_put(&o, AU_MOD_MFC); au_put(&o, AU_IID_MFC);
	au_put(&o, AU_MOD_LOG); au_put(&o, AU_IID_LOG);
	au_put(&o, AU_MOD_TDM); au_put(&o, AU_IID_TDM);
	/* module properties: 16 + 4 + 3 x 24 = 92, aligned 96 */
	au_param(&o, APM_IID, 0x08001003, 96 - 16);
	au_put(&o, 3);
	au_put(&o, AU_IID_MFC); au_put(&o, 1); au_put(&o, 0x08001015); au_put(&o, 8); au_put(&o, 1); au_put(&o, 1);
	au_put(&o, AU_IID_LOG); au_put(&o, 1); au_put(&o, 0x08001015); au_put(&o, 8); au_put(&o, 1); au_put(&o, 1);
	au_put(&o, AU_IID_TDM); au_put(&o, 1); au_put(&o, 0x08001015); au_put(&o, 8); au_put(&o, 1); au_put(&o, 0);
	au_put(&o, 0);
	/* module connections: 16 + 4 + 2 x 16 = 52, aligned 56 (+ the FE-BE one: 68, aligned 72) */
	au_param(&o, APM_IID, 0x08001004, (fe_conn ? 72 : 56) - 16);
	au_put(&o, fe_conn ? 3 : 2);
	if (fe_conn) {
		au_put(&o, TONE_IID_LOG); au_put(&o, 1); au_put(&o, AU_IID_MFC); au_put(&o, 2);
	}
	au_put(&o, AU_IID_MFC); au_put(&o, 1); au_put(&o, AU_IID_LOG); au_put(&o, 2);
	au_put(&o, AU_IID_LOG); au_put(&o, 1); au_put(&o, AU_IID_TDM); au_put(&o, 2);
	au_put(&o, 0);                  /* (pad to 8: 52 -> 56, 68 -> 72) */
	return (uint32_t)(o - b);
}

/* q6apm_graph_mgmt_cmd for one sub-graph (16 + 4 + 4 = 24) */
static uint32_t
au_mgmt(uint8_t *b, uint32_t sg)
{
	uint8_t *o = b;

	au_param(&o, APM_IID, 0x08001005, 24 - 16);
	au_put(&o, 1);
	au_put(&o, sg);
	return (uint32_t)(o - b);
}

/* level D (built after C1; defined after the amplifiers' code): the stream graph, the amplifiers, the tone */
static bool tone_fe_open(struct gchan *apps, bool fe_conn);
static void tone_fe_close(struct gchan *apps);
static bool tone_amps_prepare(void);	/* A3: the amps' level-B ready path (defined with them below) */
static bool tone_play(struct gchan *apps, vm_offset_t tlmm, uint32_t mode);
static bool audio_tone(struct gchan *apps, uint32_t mode, uint32_t audio, uint32_t smmu);

static uint32_t au_found_ctl[4];

static void
au_pins(vm_offset_t tlmm, bool on)
{
	for (unsigned i = 0; i < 4; i++) {
		vm_offset_t ctl = tlmm + 0x1000UL * au_pins_n[i];

		if (on) {
			uint32_t v;

			au_found_ctl[i] = rd(ctl);
			v = (au_found_ctl[i] & ~0x3ffu) | 1u << 2 | (au_pin_ma[i] / 2 - 1) << 6;   /* no pull, function 1 */
			if (v & (1u << 11)) {
				v |= 1u << 12;
			}
			wr(ctl, v);
		} else {
			wr(ctl, au_found_ctl[i]);
		}
	}
	settle();
	say("audio: TDM pins %s: gpio122 %#x, gpio123 %#x, gpio124 %#x, gpio125 %#x\n", on ? "set (i2s0_*)" : "given back",
	    rd(tlmm + 0x1000UL * 122), rd(tlmm + 0x1000UL * 123), rd(tlmm + 0x1000UL * 124), rd(tlmm + 0x1000UL * 125));
}

/* the clock and frame-sync pads sampled (their input bit follows the pad in any function): both levels = running */
static void
au_sample(vm_offset_t tlmm, const char *when)
{
	unsigned hi_sck = 0, hi_ws = 0, n = 4000;

	for (unsigned i = 0; i < n; i++) {
		hi_sck += rd(tlmm + 0x1000UL * 122 + 4) & 1;
		hi_ws += rd(tlmm + 0x1000UL * 125 + 4) & 1;
	}
	say("audio: %s: bit clock pad high %u of %u, frame sync pad high %u of %u (%s)\n", when, hi_sck, n, hi_ws, n,
	    hi_sck > 0 && hi_sck < n && hi_ws > 0 && hi_ws < n ? "BOTH TOGGLE: the TDM clock runs" : "not toggling");
}

/*
 * KIT3 G1, boot-arg icedsp_holdclk=1 (default 0: released at every close, as before): the LLCC island is never set up
 * here (K4 C4: no LLCC write), so the TDM PRM clock vote (PRI_TDM_IBIT) and the microphone's PRM votes are
 * held across graph closes instead of PRM_RELEASE_HW_RSC, and a later back end does not ask the held clock again. After
 * yzddmr6/onepluspad-2pro-macos 5c5f671 drivers/soc/audio/ErhaiAudio.cpp:137-186 ("holding TDM PRM clock across closes
 * (LLCC ISLAND1 not reserved)"), CapturePipeline.cpp:73 (closeClocks) and erhai-audioreach.patch ar_speaker_steps_held, from
 * piano PianoAudio (BSD-2-Clause-Patent; written here). sheng 9a69dc2d has no PRM clock code (nothing to follow). No LLCC
 * write; the ADSP is never stopped by this (the run's end stops it as before).
 */
static bool au_tdm_held;

static bool
dsp_holdclk(void)
{
	static int on = -1;

	if (on < 0) {
		uint32_t w = 0, k3 = 0;

		(void)PE_parse_boot_argn("icedsp_holdclk", &w, sizeof(w));
		if (w == 0 && PE_parse_boot_argn("icekit3", &k3, sizeof(k3)) && (k3 & 1)) {
			w = 1;          /* KIT3 icekit3 bit 0 */
		}
		on = w != 0;
		if (w != 0) {
			say("icedsp_holdclk=%u: PRM clock votes held across graph closes (LLCC ISLAND1 not set up)\n", w);
		}
	}
	return on == 1;
}

static bool au_be_runs;                 /* the back end's graph may run: started, or asked to start */

/* the back end, its graph open: the media formats, PREPARE, START (at the service's start, and after a rest: snd_graphs) */
static bool
au_be_start(struct gchan *apps)
{
	uint8_t b[128], *o = b;
	bool ok;

	au_be_runs = true;
	au_param(&o, AU_IID_MFC, 0x08001024, 24);
	au_put(&o, 48000); au_put16(&o, 32); au_put16(&o, 8);
	for (unsigned i = 0; i < 4; i++) {
		au_put16(&o, 1); au_put16(&o, 2);
	}                       /* FL FR four times: every amplifier's slot carries its side */
	ok = gpr_call(apps, APM_IID, APM_CMD_SET_CFG_, b, (uint32_t)(o - b), 0xffffffffu,
	    "APM: MFC output 48 kHz / 32 bit / 8 ch, map FL FR x 4 (all six amplifiers fed, as Linux and stock)") == 0;
	if (ok) {
		o = b;
		au_param(&o, AU_IID_LOG, 0x08001026, 4);
		au_put(&o, 1);
		ok = gpr_call(apps, APM_IID, APM_CMD_SET_CFG_, b, (uint32_t)(o - b), 0xffffffffu, "APM: LOG enabled") == 0;
	}
	if (ok) {
		o = b;
		au_param(&o, AU_IID_LOG, 0x08001031, 12);
		au_put(&o, 0x19ab); au_put(&o, 1); au_put(&o, 0);
		ok = gpr_call(apps, APM_IID, APM_CMD_SET_CFG_, b, (uint32_t)(o - b), 0xffffffffu,
		    "APM: LOG code 0x19ab tap 1") == 0;
	}
	if (ok) {   /* TDM: interface (44 -> 48), hardware endpoint format (28 -> 32), frame size factor (20 -> 24) */
		bzero(b, 104);
		o = b;
		au_param(&o, AU_IID_TDM, 0x0800101B, 48 - 16);
		au_put(&o, 0); au_put(&o, 0);
		au_put16(&o, 1); au_put16(&o, 1);
		au_put(&o, 0xff);
		au_put16(&o, 8); au_put16(&o, 32);
		au_put16(&o, 1); au_put16(&o, 0); au_put16(&o, 1); au_put16(&o, 0);
		o = b + 48;
		au_param(&o, AU_IID_TDM, 0x08001017, 32 - 16);
		au_put(&o, 48000); au_put16(&o, 32); au_put16(&o, 8); au_put(&o, 1);
		o = b + 80;
		au_param(&o, AU_IID_TDM, 0x08001018, 24 - 16);
		au_put(&o, 1);
		ok = gpr_call(apps, APM_IID, APM_CMD_SET_CFG_, b, 104, 0xffffffffu,
		    "APM: TDM 8 x 32 bit, 48 kHz, internal sync, long sync, delay 1") == 0;
	}
	if (ok) {
		uint32_t n = au_mgmt(b, AU_SG);

		ok = gpr_call(apps, APM_IID, APM_CMD_GRAPH_PREPARE_, b, n, 0xffffffffu, "APM: GRAPH_PREPARE") == 0;
	}
	if (ok) {
		uint32_t n = au_mgmt(b, AU_SG);

		ok = gpr_call(apps, APM_IID, APM_CMD_GRAPH_START_, b, n, 0xffffffffu, "APM: GRAPH_START") == 0;
	}
	return ok;
}

/* the back end's graph stopped; it stays open. True: it does not run */
static bool
au_be_stop(struct gchan *apps)
{
	uint8_t b[32];
	const uint32_t n = au_mgmt(b, AU_SG);

	au_be_runs = au_be_runs && gpr_call(apps, APM_IID, APM_CMD_GRAPH_STOP_, b, n, 0xffffffffu, "APM: GRAPH_STOP") != 0;
	return !au_be_runs;
}

/*
 * tone 0: C1 alone. tone 1 / 2 (level D, from audio_tone with C2 set up): the back end as C1, and once it runs silence
 * tone_play (the stream graph, the amplifiers, the tone) instead of the hold; tone 2 = Linux's order: the stream graph
 * opened first, the FE-BE connection in the back end's GRAPH_OPEN. The stream graph is always closed before the back
 * end. Returns C1's result, *tone_ok the tone's.
 */
static bool
audio_c1(struct gchan *apps, uint32_t tone, bool *tone_ok)
{
	uint8_t b[400], *o;
	uint32_t hold_s = 3;
	vm_offset_t tlmm;
	bool clock = false, opened = false, ok = true, fe_first = false;
	int32_t s;

	tlmm = ml_io_map(0x0f100000UL, 0xb0000UL);
	if (tlmm == 0) {
		return false;
	}
	mark(M_AUDIO, MARK_BUSY);
	(void)dsp_holdclk();    /* KIT3 G1: its line at the back end's start */
	say("audio: level C1: the speakers' back end (PRIMARY_TDM_RX_0), silence; %s\n", tone ?
	    "then level D's tone through the stream graph" : "amplifiers untouched");
	if (tone == 2) {
		fe_first = tone_fe_open(apps, false);
		if (!fe_first) {
			say("audio: level D (Linux's order): the stream graph did not open: the back end is not started\n");
			mark(M_AUDIO, MARK_FAIL);
			return false;
		}
	}
	au_sample(tlmm, "before");
	au_pins(tlmm, true);
	o = b;
	au_param(&o, GPR_PRM_IID, PARAM_ID_RSC_AUDIO_HW_CLK, 4 + 16);
	au_put(&o, 1);
	au_put(&o, CLK_PRI_TDM_IBIT); au_put(&o, TDM_BCLK_HZ); au_put(&o, 1); au_put(&o, 0);
	if (au_tdm_held) {
		s = 0;                  /* KIT3 G1: the vote held since the last close (yzddmr6: clock_already_on, no request step) */
		say("icedsp_holdclk=1: PRI_TDM_IBIT still held from the last close: not requested again\n");
	} else {
		s = gpr_call(apps, GPR_PRM_IID, PRM_REQUEST_HW_RSC, b, (uint32_t)(o - b), PRM_RSP_REQUEST_HW_RSC,
		    "PRM: PRI_TDM_IBIT 12.288 MHz requested");
	}
	clock = s == 0;
	ok = clock;
	if (ok) {
		uint32_t n = au_graph_open(b, fe_first);

		s = gpr_call(apps, APM_IID, APM_CMD_GRAPH_OPEN_, b, n, 0xffffffffu, fe_first ?
		    "APM: GRAPH_OPEN sub-graph 0x4006 + the FE-BE connection LOG 24582:1 -> MFC 0x6062:2" :
		    "APM: GRAPH_OPEN sub-graph 0x4006");
		opened = s == 0;
		ok = opened && au_be_start(apps);
	}
	if (ok && tone) {
		say("audio: THE SPEAKER BACK END RUNS (silence): level D next\n");
		au_sample(tlmm, "running");
		*tone_ok = tone_play(apps, tlmm, tone);         /* (closes the stream graph itself) */
		au_sample(tlmm, "after the tone, before the back end's stop");
	} else if (ok) {
		say("audio: THE SPEAKER BACK END RUNS (silence) -- held %u s\n", hold_s);
		au_sample(tlmm, "running");
		for (uint32_t i = 0; i < hold_s * 10; i++) {
			g_pump();
			sleep_ms(100);
		}
		au_sample(tlmm, "before the stop");
	}
	if (tone) {
		tone_fe_close(apps);    /* (no-op unless the stream graph is still open: a failure before tone_play) */
	}
	if (opened) {
		uint32_t n;

		(void)au_be_stop(apps);
		n = au_mgmt(b, AU_SG);
		(void)gpr_call(apps, APM_IID, APM_CMD_GRAPH_CLOSE_, b, n, 0xffffffffu, "APM: GRAPH_CLOSE");
	}
	if (clock && dsp_holdclk()) {
		au_tdm_held = true;     /* KIT3 G1: the vote stays (yzddmr6 ar_speaker_steps_held: no release step) */
		say("icedsp_holdclk=1: PRI_TDM_IBIT held across the close (LLCC ISLAND1 not set up): not released\n");
	} else if (clock) {
		o = b;
		au_param(&o, GPR_PRM_IID, PARAM_ID_RSC_AUDIO_HW_CLK, 4 + 4);
		au_put(&o, 1);
		au_put(&o, CLK_PRI_TDM_IBIT);
		(void)gpr_call(apps, GPR_PRM_IID, PRM_RELEASE_HW_RSC, b, (uint32_t)(o - b), PRM_RSP_RELEASE_HW_RSC,
		    "PRM: PRI_TDM_IBIT released");
	}
	au_pins(tlmm, false);
	au_sample(tlmm, "after");
	say("audio: level C1 %s\n", ok ? "PASS: opened, configured, started, stopped, closed, released" :
	    "FAILED (see the step above; whatever was opened was closed again)");
	mark(M_AUDIO, ok ? MARK_OK : MARK_FAIL);
	return ok;
}

/*
 * ---- apps SMMU, stream 0x1001 (q6apm-dais), read only (boot-arg iceaudio=1) ---------------------------------------
 * apps_smmu: iommu@15000000 (0x100000, arm,mmu-500), as arm-smmu.h: sCR0 0x0, ID0 0x20 (NUMSMRG 7:0), ID1 0x24
 * (PAGESIZE 31, NUMPAGENDXB 30:28, NUMCB 7:0); SMR(n) 0x800 + 4n (VALID 31, MASK 30:16, ID 15:0); S2CR(n) 0xc00 + 4n
 * (TYPE 17:16: 0 translate, 1 bypass, 2 fault; CBNDX 7:0); GR1 = one page up, CBAR(n) = GR1 + 4n (TYPE 17:16, VMID
 * 7:0); the context banks NUMPAGE pages up: SCTLR 0x0, TTBR0 0x20, TCR 0x30. Reads only; a bank is read only when an
 * SMR matching the stream routes it there (a bank secure to us reads as zero, a non-secure read cannot fault).
 */
static void
smmu_survey(void)
{
	/* q6apm-dais (audio data, 0x1001) and the ADSP FastRPC compute banks (sensor level 12, 0x1003-0x1007) */
	static const uint32_t streams[6] = { 0x1001, 0x1003, 0x1004, 0x1005, 0x1006, 0x1007 };
	vm_offset_t base = ml_io_map(0x15000000UL, 0x100000UL);
	uint32_t id0, id1, nsmr, ncb, page, npage;

	if (base == 0) {
		return;
	}
	id0 = rd(base + 0x20);
	id1 = rd(base + 0x24);
	nsmr = id0 & 0xff;
	ncb = id1 & 0xff;
	page = (id1 >> 31) ? 0x10000 : 0x1000;
	npage = 1u << (((id1 >> 28) & 7) + 1);
	say("smmu: apps SMMU: sCR0 %#x, ID0 %#x (%u stream match registers), ID1 %#x (%u context banks, %u KB pages, "
	    "banks from +%#x)\n", rd(base), id0, nsmr, id1, ncb, page / 1024, npage * page);
	for (unsigned k = 0; k < 6; k++) {
		uint32_t sid = streams[k], matches = 0;

		for (uint32_t n = 0; n < nsmr && n < 128; n++) {
			uint32_t smr = rd(base + 0x800 + 4 * n), id = smr & 0xffff, mask = (smr >> 16) & 0x7fff, s2cr;

			if (!(smr >> 31) || ((sid ^ id) & ~mask & 0x7fff) != 0) {
				continue;
			}
			matches++;
			s2cr = rd(base + 0xc00 + 4 * n);
			say("smmu: stream %#x matches SMR %u = %#x (id %#x mask %#x): S2CR %#x (type %u = %s, bank %u)\n", sid, n,
			    smr, id, mask, s2cr, (s2cr >> 16) & 3, ((s2cr >> 16) & 3) == 0 ? "translate" : ((s2cr >> 16) & 3) == 1 ?
			    "bypass" : "fault", s2cr & 0xff);
			if (((s2cr >> 16) & 3) == 0 && (s2cr & 0xff) < ncb &&
			    npage * page + ((s2cr & 0xff) + 1) * page <= 0x100000) {
				uint32_t cb = s2cr & 0xff, cbar = rd(base + page + 4 * cb);
				vm_offset_t cbb = base + npage * page + cb * page;

				say("smmu:   bank %u: CBAR %#x (type %u, vmid %u), SCTLR %#x (M %u), TCR %#x, TTBR0 %#x_%08x\n", cb,
				    cbar, (cbar >> 16) & 3, cbar & 0xff, rd(cbb), rd(cbb) & 1, rd(cbb + 0x30), rd(cbb + 0x24),
				    rd(cbb + 0x20));
			}
		}
		say("smmu: stream %#x: %u matching stream match register(s)%s\n", sid, matches, matches ? "" :
		    " -- none: not configured (the unmatched-stream default of sCR0 applies)");
	}
	/*
	 * For audio C2's design (read only): which stream match registers are free (VALID 0), which context banks are
	 * routed to by a valid S2CR, and which banks look unused (not routed, SCTLR.M 0, CBAR 0). A bank secure to us
	 * reads as zero, so "looks unused" is only a candidate -- the design re-reads it right before any use.
	 */
	{
		static uint8_t routed[256];
		char line[200];
		int n = 0;
		uint32_t valid = 0, free_smr = 0, cand = 0, busy = 0;

		bzero(routed, sizeof(routed));
		line[0] = 0;
		for (uint32_t i = 0; i < nsmr && i < 128; i++) {
			uint32_t smr = rd(base + 0x800 + 4 * i), s2cr = rd(base + 0xc00 + 4 * i);

			if (smr >> 31) {
				valid++;
				if (((s2cr >> 16) & 3) == 0) {
					routed[s2cr & 0xff] = 1;
				}
			} else {
				if (free_smr < 12 && n < (int)sizeof(line) - 8) {
					n += snprintf(line + n, sizeof(line) - (size_t)n, " %u", i);
				}
				free_smr++;
			}
		}
		say("smmu: %u of %u stream match registers valid, %u free; first free:%s\n", valid, nsmr, free_smr, line);
		n = 0;
		line[0] = 0;
		for (uint32_t cb = 0; cb < ncb && npage * page + (cb + 1) * page <= 0x100000; cb++) {
			uint32_t sctlr = rd(base + npage * page + cb * page), cbar = rd(base + page + 4 * cb);

			if (routed[cb] || (sctlr & 1) || cbar != 0) {
				busy++;
				continue;
			}
			if (cand < 12 && n < (int)sizeof(line) - 8) {
				n += snprintf(line + n, sizeof(line) - (size_t)n, " %u", cb);
			}
			cand++;
		}
		say("smmu: %u of %u context banks routed or set up, %u look unused; first unused:%s\n", busy, ncb, cand, line);
	}
}

/*
 * ---- Audio level C2 (boot-arg icesmmu=1, OFF by default: the owner's decision) -------------------------------------
 * Option A of ICELAND-PLAN's morning question: the DSP's audio streams reach ONE buffer of ours through a context bank
 * of ours. As Linux's arm-smmu / io-pgtable-arm for the q6apm-dais device (`iommus = <&apps_smmu 0x1001 0x80>,
 * <&apps_smmu 0x1041 0x20>`):
 *   SMR icesmmu_smr (9): VALID | MASK 0x80 << 16 | ID 0x1001; SMR icesmmu_smr + 1 (10): VALID | 0x20 << 16 | 0x1041;
 *   their S2CRs: TYPE translate | CBNDX icesmmu_cb (7);
 *   bank 7: CBA2R VA64; CBAR type 1 (stage 1, stage 2 bypass) | BPSHCFG NSH | MEMATTR WB; TCR2 PASIZE 40 bit;
 *   TCR EPD1 | TG0 4K | SH0 inner | ORGN0/IRGN0 WBWA (the SMMU is dma-coherent) | T0SZ 32 (a 4 GB space, walk from
 *   level 1); MAIR0 = io-pgtable's (NC 0x44, WBRWA 0xff, device 0x04, INC_OWBRWA 0xf4); TTBR0 = our level-1 table |
 *   ASID 7 << 48; TLBIASID + sync; SCTLR CFRE | AFE | TRE | M | S1_ASIDPNE (no fault interrupt: nothing handles it);
 *   one 64 KB buffer at IOVA 0x10000000: 16 level-3 pages, normal non-cacheable (the DSP is not coherent:
 *   q6apm-dais has no dma-coherent), access flag, read/write, not executable. P123-96 (icemic_od=1): 16 more behind it for
 *   the microphone, in the tables from the start, given to the DSP as a region of its own only while macOS records.
 * Before any write: the two SMRs must read invalid, their S2CRs as found by the survey, bank 7 unrouted, SCTLR.M 0, CBAR
 * 0 -- else nothing is written. The DSP is then given the IOVA (APM_CMD_SHARED_MEM_MAP_REGIONS, as q6apm
 * __q6apm_map_memory_fixed_region; its handle comes back), the bank's fault status read, the region unmapped
 * (APM_CMD_SHARED_MEM_UNMAP_REGIONS), and everything put back in reverse: SMRs invalid first (the streams fault again
 * as before), S2CRs, SCTLR 0, TLB, the bank's page registers (TTBR0, TCR, TCR2, MAIR0) to 0. Level D (the tone) uses
 * the mapping in between.
 * NOT put back: the bank's CBAR / CBA2R (global register space 1). ipad17f / 17g (31 Oct): writing CBAR(7) back to its
 * found 0 (= type 0, a stage-2 context, VMID 0) was answered with a synchronous external abort (ESR "implementation
 * specific error", PC on that very store; every write before it -- SMR, S2CR, SCTLR, TLBIASID, TLBSYNC, FSR, TTBR0,
 * TCR, TCR2, MAIR0 -- went through): on this SoC the hypervisor (Gunyah) owns the stage-2 side of the apps SMMU and
 * refuses a stage-2 context type from EL1. Linux never writes them on a teardown either: arm_smmu_destroy_domain_context
 * -> arm_smmu_write_context_bank(idx) with no cfg writes SCTLR = 0 only, and arm_smmu_write_sme (S2CR, then SMR) for the
 * streams. Bank 7 is left with our CBAR 0x1f300 / CBA2R 1 and SCTLR.M 0, unrouted (no SMR points at it): inert. The
 * setup accepts that leftover (CBAR exactly ours) as free on a later C2 in the same boot.
 */
#define C2_IOVA                 0x10000000ull
#define C2_BUF_SIZE             0x10000u
#define C2_MIC_SIZE             0x10000u        /* P123-96: the microphone's window, right behind: IOVA 0x10010000 */
#define C2_TABLES_SIZE          0x4000u         /* three 4 KB tables, whatever the kernel's page size (w4-audio) */
#define C2_ASID                 (c2.bank)       /* FIX-682: the bank (Linux: cfg->asid = cfg->cbndx); 7 as before */
#define C2_CBAR                 (1u << 16 | 3u << 8 | 0xfu << 12)       /* 0x1f300: type 1, BPSHCFG NSH, WB */

/*
 * ---- FIX-682: the slots of our two apps-SMMU domains (C2 audio, 22a FastRPC) ---------------------------------------
 * Since kit1 the QcomIris video driver takes its domain at ~103 s with sheng's picker (Sm8550AppsSmmu.c
 * sm8550_apps_smmu_pick: one invalid SMR per SID, the first bank >= 1 no valid SMR routes with CBAR 0, CBA2R 0,
 * SCTLR.M 0 and no FSR fault bits 0xc00001fe): on the tablet SMR 9-12 (SIDs 0x1940/0x1943/0x1944/0x1a20) + bank 7 --
 * exactly the fixed defaults below (C2 9/10 + 7, 22a 11/12 + 8), chosen before video existed (k1v/k2t/i68t: "c2: bank 7
 * is routed by SMR 9", "frpc: SMR 11 0x80001944 / 12 0x80001a20 ... not free" -> no tone, no sensors). The rule now:
 * today's pair / bank when free; else the first free pair (two consecutive invalid SMRs) and sheng's first free bank
 * (>= 1, unrouted, SCTLR.M 0, no fault bits; CBAR 0 or our own leftover C2_CBAR, which C2's teardown leaves). A boot
 * word (icesmmu_smr / icesmmu_cb, icefrpc_smr / icefrpc_cb) still fixes a slot (no search). Reads only.
 */
/* FIX682-PICK-BEGIN */
static bool
adsp_smmu_bank_free(vm_offset_t smmu, uint32_t nsmr, uint32_t page, uint32_t npage, uint32_t bank)
{
	vm_offset_t cb = smmu + npage * page + bank * page;
	uint32_t cbar = rd(smmu + page + 4 * bank);

	for (uint32_t i = 0; i < nsmr && i < 128; i++) {
		uint32_t s2cr = rd(smmu + 0xc00 + 4 * i);

		if ((rd(smmu + 0x800 + 4 * i) >> 31) && ((s2cr >> 16) & 3) == 0 && (s2cr & 0xff) == bank) {
			return false;
		}
	}
	return !(rd(cb) & 1) && (cbar == 0 || cbar == C2_CBAR) && !(rd(cb + 0x58) & 0xc00001feu);
}

/* *smr / *bank hold the defaults (or the boot word's value: fixed); false: nothing free */
static bool
adsp_smmu_pick(vm_offset_t smmu, uint32_t nsmr, uint32_t ncb, uint32_t page, uint32_t npage, bool smr_fixed,
    bool bank_fixed, uint32_t *smr, uint32_t *bank)
{
	uint32_t lim = nsmr < 128 ? nsmr : 128, i, b;

	if (!smr_fixed && (*smr + 1 >= lim || (rd(smmu + 0x800 + 4 * *smr) >> 31) ||
	    (rd(smmu + 0x800 + 4 * (*smr + 1)) >> 31))) {
		for (i = 0; i + 1 < lim; i++) {
			if (!(rd(smmu + 0x800 + 4 * i) >> 31) && !(rd(smmu + 0x800 + 4 * (i + 1)) >> 31)) {
				break;
			}
		}
		if (i + 1 >= lim) {
			return false;
		}
		*smr = i;
	}
	if (!bank_fixed && (*bank == 0 || *bank >= ncb || npage * page + (*bank + 1) * page > 0x100000 ||
	    !adsp_smmu_bank_free(smmu, nsmr, page, npage, *bank))) {
		for (b = 1; b < ncb && npage * page + (b + 1) * page <= 0x100000; b++) {
			if (adsp_smmu_bank_free(smmu, nsmr, page, npage, b)) {
				break;
			}
		}
		if (b >= ncb || npage * page + (b + 1) * page > 0x100000) {
			return false;
		}
		*bank = b;
	}
	return true;
}
/* FIX682-PICK-END */
/*
 * SMR-READBACK (always on): the stream pair at *smr (S2CR first, SMR VALID last, arm_smmu_write_sme) written and read
 * back. The hypervisor vets SMR writes against the device tree's iommus (u0er / unixnu-xiaomi17u 0501:5015: Gunyah, an
 * SMR with an unlisted SID reads back 0), so a write is not proof. On a mismatch the pair is put back as found and the
 * next free pair tried (a fixed pair, icesmmu_smr / icefrpc_smr: no search); false when none took, every SMR put back.
 * found_smr / found_s2cr: the pair that took, as it was found (for the teardown).
 */
static void c2_teardown(void);
static void fx_teardown(void);

static bool
adsp_smr_pair_set(const char *who, vm_offset_t smmu, uint32_t nsmr, uint32_t bank, const uint32_t want[2], bool fixed,
    uint32_t *smr, uint32_t found_smr[2], uint32_t found_s2cr[2])
{
	uint32_t lim = nsmr < 128 ? nsmr : 128, tries = 0;

	for (uint32_t at = *smr; at + 1 < lim && tries < 8; at++) {
		uint32_t got[2], f[2], s[2];

		for (int k = 0; k < 2; k++) {
			f[k] = rd(smmu + 0x800 + 4 * (at + k));
			s[k] = rd(smmu + 0xc00 + 4 * (at + k));
		}
		if ((f[0] >> 31) || (f[1] >> 31)) {
			if (fixed) {
				break;
			}
			continue;                       /* not free: the next pair */
		}
		tries++;
		wr(smmu + 0xc00 + 4 * at, bank);
		wr(smmu + 0xc00 + 4 * (at + 1), bank);
		settle();
		wr(smmu + 0x800 + 4 * at, want[0]);
		wr(smmu + 0x800 + 4 * (at + 1), want[1]);
		settle();
		got[0] = rd(smmu + 0x800 + 4 * at);
		got[1] = rd(smmu + 0x800 + 4 * (at + 1));
		if (got[0] == want[0] && got[1] == want[1]) {
			if (at != *smr) {
				say("%s: SMR %u/%u took the streams (read back)\n", who, at, at + 1);
			}
			*smr = at;
			memcpy(found_smr, f, sizeof(f));
			memcpy(found_s2cr, s, sizeof(s));
			return true;
		}
		say("%s: SMR %u/%u read back %#x/%#x, written %#x/%#x: not taken (the hypervisor vets SMRs against the device "
		    "tree): put back%s\n", who, at, at + 1, got[0], got[1], want[0], want[1], fixed ? "" : ", the next free pair");
		wr(smmu + 0x800 + 4 * at, f[0]);
		wr(smmu + 0x800 + 4 * (at + 1), f[1]);
		settle();
		wr(smmu + 0xc00 + 4 * at, s[0]);
		wr(smmu + 0xc00 + 4 * (at + 1), s[1]);
		settle();
		if (fixed) {
			break;
		}
	}
	say("%s: no SMR pair took the streams (%u tried): nothing is left in the stream match registers\n", who, tries);
	return false;
}
/*
 * The address the DSP is given (map and every data buffer): the IOVA with the stream tag in bits 32+, as q6apm-dai.c
 * does: prtd->phys = dma_addr | (sid << 32), sid = the q6apm-dais node's first iommus SID 0x1001 & SID_MASK_DEFAULT
 * (0xf) = 1; __q6apm_map_memory_fixed_region and q6apm_write_async pass it as lsw / msw. ipad17n (stage 3, 31 Oct)
 * hard-hung the SoC at the DSP's first read of a buffer given as msw 0 (17m, the same set-up with no buffer sent,
 * did not): without the tag the DSP's DMA does not go out as stream 0x1001 through bank 7 at IOVA 0x10000000.
 * Read-only references that do the same (credited, nothing copied): superboyyy/hakios-arm64e-dada redwood_sound.c
 * (AUDIO_STREAM_BITS 1 << 32 on every address, "the stream's low bits (0x1801 & 0xf)"; its SMMU undo writes SMR,
 * S2CR, SCTLR only -- no CBAR, as C2's teardown now) and ShueiTsuki/data-a-live 0234/0271 (SPK_SID_INDEX 1 in the
 * msw of the APM map and of every WR_SH_MEM_EP buffer; their first sound on SM8850).
 */
#define C2_SID_TAG              1ull
#define C2_DSP_ADDR             (C2_IOVA | C2_SID_TAG << 32)

/*
 * ---- the UFS census around our apps-SMMU banks (7: audio C2, 8: FastRPC) ------------------------------------------
 * As icepcie's around its bank 9 (hakios_iceland_pcie.c ufs_census): the UFS's stream in the shared apps SMMU -- SMR 0,
 * S2CR 0, and the bank S2CR 0 routes to (its SCTLR, TTBR0 low) -- read before our first write to a bank and again after
 * that bank is put back. A census that reads all-ones is not one: nothing is written then. Afterwards "unchanged" or
 * "CHANGED" is logged (the put-back is complete either way). Reads only.
 */
struct ufs_census {
	uint32_t v[4];
};

static bool
ufs_census(vm_offset_t smmu, uint32_t page, uint32_t npage, uint32_t ncb, const char *who, const char *when,
    struct ufs_census *c, bool compare)
{
	uint32_t s2cr0 = rd(smmu + 0xc00), v[4] = { rd(smmu + 0x800), s2cr0, 0, 0 }, bank = s2cr0 & 0xff;
	bool routed = ((s2cr0 >> 16) & 3) == 0 && bank < ncb && npage * page + (bank + 1) * page <= 0x100000;

	if (routed) {
		v[2] = rd(smmu + npage * page + bank * page);
		v[3] = rd(smmu + npage * page + bank * page + 0x20);
	}
	say("%s: smmu UFS %s: SMR0 %08x S2CR0 %08x bank %u SCTLR %08x TTBR0 %08x%s\n", who, when, v[0], v[1],
	    routed ? bank : 0, v[2], v[3], !compare ? "" : memcmp(v, c->v, sizeof(v)) == 0 ? " (unchanged)" : " (CHANGED)");
	if (!compare) {
		memcpy(c->v, v, sizeof(v));
		if (v[0] == 0xffffffffu || v[1] == 0xffffffffu || (routed && (v[2] == 0xffffffffu || v[3] == 0xffffffffu))) {
			say("%s: smmu REFUSED: the UFS census reads all-ones: nothing written\n", who);
			return false;
		}
	}
	return true;
}

struct c2_state {
	vm_offset_t smmu, cb;           /* the SMMU's registers, our bank's page */
	uint32_t smr, bank, page, npage, ncb;
	struct ufs_census census;
	uint32_t found_smr[2], found_s2cr[2], found_cbar, found_cba2r;
	vm_offset_t tables, buf;        /* kernel memory: 3 page tables (one 16 KB page), the 64 KB buffer */
	bool live;
};
static struct c2_state c2;
static bool mic_od_on(void);

static void
c2_tlb_sync(void)
{
	wr(c2.cb + 0x610, C2_ASID);                     /* CB_S1_TLBIASID */
	wr(c2.cb + 0x7f0, 0);                           /* CB_TLBSYNC */
	for (int i = 0; i < 1000 && (rd(c2.cb + 0x7f4) & 1); i++) {      /* CB_TLBSTATUS.SACTIVE */
		delay_for_interval(10, NSEC_PER_USEC);
	}
}

static void
c2_clean(vm_offset_t va, vm_size_t size)
{
	for (vm_offset_t l = va & ~63ul; l < va + size; l += 64) {
		__asm__ volatile ("dc civac, %0" : : "r" (l) : "memory");
	}
	settle();
}

/* the bank and both SMRs set up; false (nothing written) if any of them is not as the survey found it */
static bool
c2_setup(void)
{
	uint32_t id0, id1, nsmr, ncb;
	uint64_t *l1, *l2, *l3, pa1, pa2, pa3;
	const uint32_t bytes = C2_BUF_SIZE + (mic_od_on() ? C2_MIC_SIZE : 0);
	bool fsmr, fcb;

	c2.smr = 9;
	c2.bank = 7;
	fsmr = PE_parse_boot_argn("icesmmu_smr", &c2.smr, sizeof(c2.smr));
	fcb = PE_parse_boot_argn("icesmmu_cb", &c2.bank, sizeof(c2.bank));
	if (c2.smmu == 0) {                     /* (mapped once: P123-95's restart comes here again) */
		c2.smmu = ml_io_map(0x15000000UL, 0x100000UL);
	}
	if (c2.smmu == 0) {
		return false;
	}
	id0 = rd(c2.smmu + 0x20);
	id1 = rd(c2.smmu + 0x24);
	nsmr = id0 & 0xff;
	ncb = id1 & 0xff;
	c2.page = (id1 >> 31) ? 0x10000 : 0x1000;
	c2.npage = 1u << (((id1 >> 28) & 7) + 1);
	if (!adsp_smmu_pick(c2.smmu, nsmr, ncb, c2.page, c2.npage, fsmr, fcb, &c2.smr, &c2.bank)) {
		say("c2: slots: no free SMR pair or bank (%u SMRs, %u banks): nothing written\n", nsmr, ncb);
		return false;
	}
	say("c2: slots: SMR %u/%u (%s), bank %u (%s), ASID %u\n", c2.smr, c2.smr + 1, fsmr ? "icesmmu_smr" : c2.smr == 9 ?
	    "default" : "first free pair, 9/10 taken", c2.bank, fcb ? "icesmmu_cb" : c2.bank == 7 ? "default" :
	    "first free, 7 taken", C2_ASID);
	if (c2.smr + 1 >= nsmr || c2.bank >= ncb || c2.npage * c2.page + (c2.bank + 1) * c2.page > 0x100000) {
		say("c2: SMR %u / bank %u out of range (%u SMRs, %u banks): nothing written\n", c2.smr, c2.bank, nsmr, ncb);
		return false;
	}
	c2.cb = c2.smmu + c2.npage * c2.page + c2.bank * c2.page;
	for (int k = 0; k < 2; k++) {
		c2.found_smr[k] = rd(c2.smmu + 0x800 + 4 * (c2.smr + k));
		c2.found_s2cr[k] = rd(c2.smmu + 0xc00 + 4 * (c2.smr + k));
	}
	c2.found_cbar = rd(c2.smmu + c2.page + 4 * c2.bank);
	c2.found_cba2r = rd(c2.smmu + c2.page + 0x800 + 4 * c2.bank);
	for (uint32_t i = 0; i < nsmr && i < 128; i++) {
		uint32_t s2cr = rd(c2.smmu + 0xc00 + 4 * i);

		if ((rd(c2.smmu + 0x800 + 4 * i) >> 31) && ((s2cr >> 16) & 3) == 0 && (s2cr & 0xff) == c2.bank) {
			say("c2: bank %u is routed by SMR %u: nothing written\n", c2.bank, i);
			return false;
		}
	}
	if ((c2.found_smr[0] >> 31) || (c2.found_smr[1] >> 31) || (rd(c2.cb) & 1) || (c2.found_cbar != 0 &&
	    c2.found_cbar != C2_CBAR)) {
		say("c2: SMR %u %#x / %u %#x, bank %u SCTLR %#x CBAR %#x: not free: nothing written\n", c2.smr, c2.found_smr[0],
		    c2.smr + 1, c2.found_smr[1], c2.bank, rd(c2.cb), c2.found_cbar);
		return false;
	}
	c2.ncb = ncb;
	if (!ufs_census(c2.smmu, c2.page, c2.npage, ncb, "c2", "before", &c2.census, false)) {
		return false;
	}
	/*
	 * page tables: level 1 at +0, level 2 at +4 KB, level 3 at +8 KB of 16 KB of zeroed memory; the 64 KB buffer.
	 * (w4-audio: 16 KB by its size, C2_TABLES_SIZE, not "one page": iPadOS's kernel has 16 KB pages, this macOS kernel
	 * 4 KB ones, and PAGE_SIZE gave the level 1 table alone -- tablet run w4-audio-2l 20261115-232933 stopped in a
	 * translation fault on the level 2 entry, tables + 0x1400. Each table's physical address is looked up on its own.)
	 */
	if (c2.tables != 0 && c2.buf != 0) {
		/* P123-95: set up once more in this boot (the sound service's restart): the same memory again, not more of it */
		bzero((void *)c2.tables, C2_TABLES_SIZE);
		bzero((void *)c2.buf, bytes);
	} else if (kmem_alloc(kernel_map, &c2.tables, C2_TABLES_SIZE, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) !=
	    KERN_SUCCESS || kmem_alloc(kernel_map, &c2.buf, bytes, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
	    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		say("c2: no memory\n");
		return false;
	}
	l1 = (uint64_t *)c2.tables;
	l2 = (uint64_t *)(c2.tables + 0x1000);
	l3 = (uint64_t *)(c2.tables + 0x2000);
	pa1 = kvtophys(c2.tables);
	pa2 = kvtophys(c2.tables + 0x1000);
	pa3 = kvtophys(c2.tables + 0x2000);
	l1[(C2_IOVA >> 30) & 0x1ff] = pa2 | 3;                          /* table */
	l2[(C2_IOVA >> 21) & 0x1ff] = pa3 | 3;                          /* table */
	for (uint32_t i = 0; i < bytes / 0x1000; i++) {
		uint64_t pa = kvtophys(c2.buf + i * 0x1000);

		/* page | AF | inner shareable | unprivileged read/write | AttrIndx 0 (NC) | nG | XN */
		l3[((C2_IOVA >> 12) & 0x1ff) + i] = (pa & 0xfffffffff000ull) | 3 | 1ull << 10 | 3ull << 8 | 1ull << 6 |
		    0ull << 2 | 1ull << 11 | 3ull << 53;
	}
	c2_clean(c2.tables, C2_TABLES_SIZE);
	c2_clean(c2.buf, bytes);
	say("c2: tables at %#llx / %#llx / %#llx, buffer %u KB at IOVA %#llx (first page %#llx)\n", pa1, pa2, pa3, bytes / 1024,
	    C2_IOVA, kvtophys(c2.buf));
	/* the bank, as arm_smmu_write_context_bank: CBA2R, CBAR, TCR2, TTBR0, TCR, MAIR, then SCTLR */
	wr(c2.smmu + c2.page + 0x800 + 4 * c2.bank, 1);                /* VA64 */
	wr(c2.smmu + c2.page + 4 * c2.bank, C2_CBAR);
	if (rd(c2.smmu + c2.page + 4 * c2.bank) != C2_CBAR) {           /* FIX-682: a bank not ours reads back other */
		say("c2: bank %u CBAR reads %#x after the write: not ours: nothing routed\n", c2.bank,
		    rd(c2.smmu + c2.page + 4 * c2.bank));
		return false;
	}
	wr(c2.cb + 0x10, 2);                                            /* TCR2: PASIZE 40 bit */
	wr(c2.cb + 0x20, (uint32_t)pa1);
	wr(c2.cb + 0x24, (uint32_t)(pa1 >> 32) | C2_ASID << 16);
	wr(c2.cb + 0x30, 1u << 23 | 0u << 14 | 3u << 12 | 1u << 10 | 1u << 8 | 32u);
	wr(c2.cb + 0x38, 0x44u | 0xffu << 8 | 0x04u << 16 | 0xf4u << 24);
	wr(c2.cb + 0x3c, 0);
	c2_tlb_sync();
	wr(c2.cb + 0x58, rd(c2.cb + 0x58));                            /* FSR: clear stale bits */
	wr(c2.cb, 1u << 5 | 1u << 2 | 1u << 1 | 1u << 0 | 1u << 12);
	settle();
	/* the streams: S2CR first, SMR VALID last (arm_smmu_write_sme); SMR-READBACK: read back, else the next free pair */
	{
		static const uint32_t want[2] = { 1u << 31 | 0x80u << 16 | 0x1001, 1u << 31 | 0x20u << 16 | 0x1041 };

		if (!adsp_smr_pair_set("c2", c2.smmu, nsmr, c2.bank, want, fsmr, &c2.smr, c2.found_smr, c2.found_s2cr)) {
			c2.live = true;
			c2_teardown();          /* the bank as found (its streams were put back already) */
			return false;
		}
	}
	c2.live = true;
	say("c2: SMMU SET: SMR %u = %#x, SMR %u = %#x, S2CR %#x %#x; bank %u CBAR %#x SCTLR %#x TCR %#x TTBR0 %#x_%08x "
	    "FSR %#x\n", c2.smr, rd(c2.smmu + 0x800 + 4 * c2.smr), c2.smr + 1, rd(c2.smmu + 0x800 + 4 * (c2.smr + 1)),
	    rd(c2.smmu + 0xc00 + 4 * c2.smr), rd(c2.smmu + 0xc00 + 4 * (c2.smr + 1)), c2.bank,
	    rd(c2.smmu + c2.page + 4 * c2.bank), rd(c2.cb), rd(c2.cb + 0x30), rd(c2.cb + 0x24), rd(c2.cb + 0x20),
	    rd(c2.cb + 0x58));
	return true;
}

static void
c2_fault_report(const char *when)
{
	if (c2.live) {
		say("c2: %s: bank %u FSR %#x FAR %#x_%08x FSYNR0 %#x\n", when, c2.bank, rd(c2.cb + 0x58), rd(c2.cb + 0x64),
		    rd(c2.cb + 0x60), rd(c2.cb + 0x68));
	}
}

/* one teardown write, named first: global space 0 (SMR / S2CR) or our bank's page */
static void
c2_twr(const char *reg, uint32_t off, uint32_t val, bool bank)
{
	vm_offset_t a = (bank ? c2.cb : c2.smmu) + off;

	say("c2: teardown: %s %s+%#x (%#llx) = %#x\n", reg, bank ? "bank" : "GR0", off,
	    0x15000000ull + (uint64_t)(a - c2.smmu), val);
	wr(a, val);
}

static void
c2_teardown(void)
{
	if (!c2.live) {
		return;
	}
	c2_fault_report("before the teardown");
	/*
	 * Only accesses the setup made (and 17f / 17g's teardown passed) to the same registers, each named on the console
	 * before it is made (a next failure names its register); no global-space register beyond SMR / S2CR, no
	 * TLBIALLNSNH / TLBIVMID, no CBAR / CBA2R (see above). Linux's order: the streams (arm_smmu_write_sme) before the
	 * bank (arm_smmu_write_context_bank SCTLR = 0); here SMR VALID first so a late DSP access faults at once.
	 */
	c2_twr("SMR (VALID off)", 0x800 + 4 * c2.smr, c2.found_smr[0], false);
	c2_twr("SMR (VALID off)", 0x800 + 4 * (c2.smr + 1), c2.found_smr[1], false);
	settle();
	c2_twr("S2CR (as found)", 0xc00 + 4 * c2.smr, c2.found_s2cr[0], false);
	c2_twr("S2CR (as found)", 0xc00 + 4 * (c2.smr + 1), c2.found_s2cr[1], false);
	settle();
	c2_twr("SCTLR (M off)", 0x0, 0, true);
	settle();
	say("c2: teardown: bank %u TLBIASID %u + TLBSYNC (as the setup)\n", c2.bank, C2_ASID);
	c2_tlb_sync();
	c2_twr("FSR (clear)", 0x58, rd(c2.cb + 0x58), true);
	c2_twr("TTBR0 low", 0x20, 0, true);
	c2_twr("TTBR0 high", 0x24, 0, true);
	c2_twr("TCR", 0x30, 0, true);
	c2_twr("TCR2", 0x10, 0, true);
	c2_twr("MAIR0", 0x38, 0, true);
	settle();
	c2.live = false;
	say("c2: SMMU PUT BACK: SMR %u = %#x, SMR %u = %#x, S2CR %#x %#x, bank %u SCTLR %#x TTBR0 %#x_%08x TCR %#x; CBAR %#x "
	    "CBA2R %#x left as set (found %#x / %#x: the hypervisor refuses a stage-2 CBAR from EL1; unrouted, M off)\n",
	    c2.smr, rd(c2.smmu + 0x800 + 4 * c2.smr), c2.smr + 1, rd(c2.smmu + 0x800 + 4 * (c2.smr + 1)),
	    rd(c2.smmu + 0xc00 + 4 * c2.smr), rd(c2.smmu + 0xc00 + 4 * (c2.smr + 1)), c2.bank, rd(c2.cb), rd(c2.cb + 0x24),
	    rd(c2.cb + 0x20), rd(c2.cb + 0x30), rd(c2.smmu + c2.page + 4 * c2.bank),
	    rd(c2.smmu + c2.page + 0x800 + 4 * c2.bank), c2.found_cbar, c2.found_cba2r);
	(void)ufs_census(c2.smmu, c2.page, c2.npage, c2.ncb, "c2", "after", &c2.census, true);
	/* (the tables and the buffer stay allocated: a late DSP access would find a faulting stream, never freed memory) */
}

/*
 * APM_CMD_SHARED_MEM_MAP_REGIONS as __q6apm_map_memory_fixed_region (the command at the GPR payload's start); the token
 * is the front end's graph id (q6apm-dai.c q6apm_dai_memory_map: cpu_dai->driver->id): 1 for C2 / the tone (2, the
 * capture front end MultiMedia3, for the microphone's window: r2_startup)
 */
static uint32_t
c2_dsp_map(struct gchan *apps)
{
	uint8_t pkt[24 + 36];
	uint32_t *w = (uint32_t *)pkt, seq = gpr_rx_seq, size = sizeof(pkt);
	uint64_t t0 = now_us();

	bzero(pkt, sizeof(pkt));
	w[0] = 0 | 6u << 4 | size << 8;
	w[1] = GPR_DOMAIN_ADSP | GPR_DOMAIN_APPS << 8;
	w[2] = APM_IID;
	w[3] = APM_IID;
	w[4] = 1;                                       /* token: the graph id */
	w[5] = 0x0100100Cu;
	w[6] = 3u | 1u << 16;                           /* SHMEM8_4K pool, one region */
	w[7] = 0;                                       /* property flag */
	w[8] = (uint32_t)C2_DSP_ADDR;
	w[9] = (uint32_t)(C2_DSP_ADDR >> 32);           /* the stream tag (q6apm-dai: | sid << 32) */
	w[10] = C2_BUF_SIZE;
	if (!g_tx_data(apps, pkt, size)) {
		return 0;
	}
	while (now_us() - t0 < 2000000ull && !g_broken) {
		g_pump();
		if (gpr_rx_seq != seq) {
			seq = gpr_rx_seq;
			if (gpr_rx_opcode == 0x02001001u) {
				say("c2: APM: SHARED_MEM_MAP_REGIONS of IOVA %#llx (64 KB): HANDLE %#x\n", C2_IOVA, gpr_rx_w0);
				return gpr_rx_w0;
			}
			if (gpr_rx_opcode == GPR_BASIC_RSP_RESULT && gpr_rx_w0 == 0x0100100Cu) {
				say("c2: APM: SHARED_MEM_MAP_REGIONS: REFUSED (status %#x)\n", gpr_rx_w1);
				return 0;
			}
		}
		sleep_ms(1);
	}
	say("c2: APM: SHARED_MEM_MAP_REGIONS: NO ANSWER\n");
	return 0;
}

static void
c2_dsp_unmap(struct gchan *apps, uint32_t handle)
{
	uint8_t pkt[24 + 16 + 4];
	uint32_t *w = (uint32_t *)pkt, seq = gpr_rx_seq, size = sizeof(pkt);
	uint64_t t0 = now_us();

	bzero(pkt, sizeof(pkt));
	w[0] = 0 | 6u << 4 | size << 8;
	w[1] = GPR_DOMAIN_ADSP | GPR_DOMAIN_APPS << 8;
	w[2] = APM_IID;
	w[3] = APM_IID;
	w[4] = 1;
	w[5] = 0x0100100Du;
	w[6] = handle;
	if (!g_tx_data(apps, pkt, size)) {
		return;
	}
	while (now_us() - t0 < 2000000ull && !g_broken) {
		g_pump();
		if (gpr_rx_seq != seq) {
			seq = gpr_rx_seq;
			if (gpr_rx_opcode == GPR_BASIC_RSP_RESULT && gpr_rx_w0 == 0x0100100Du) {
				say("c2: APM: SHARED_MEM_UNMAP_REGIONS %#x: %s (status %#x)\n", handle, gpr_rx_w1 ? "REFUSED" : "OK",
				    gpr_rx_w1);
				return;
			}
		}
		sleep_ms(1);
	}
	say("c2: APM: SHARED_MEM_UNMAP_REGIONS: NO ANSWER\n");
}

/*
 * ---- Sensor level 22a (boot-arg icefrpc=1, OFF by default): the apps-SMMU bank for FastRPC session 3 ------------------
 * C2's method for the ADSP's FastRPC compute bank compute-cb@3 (kaanapali.dtsi fastrpc "fastrpcglink-apps-dsp":
 * iommus <&apps_smmu 0x1003 0x80>, <&apps_smmu 0x1043 0x20>, dma-coherent): SMR icefrpc_smr (11) = VALID | 0x80 << 16 |
 * 0x1003, SMR 12 = VALID | 0x20 << 16 | 0x1043, their S2CRs -> bank icefrpc_cb (8); bank 8 as C2's bank 7 (CBA2R VA64,
 * CBAR 0x1f300, TCR2 40 bit, TCR as C2, MAIR0 io-pgtable's, TTBR0 our table | ASID 8 << 48, TLBIASID + sync, SCTLR as
 * C2) -- except the pages: the bank is dma-coherent, so they are normal write-back cacheable (AttrIndx 1 = 0xff), inner
 * shareable, as io-pgtable-arm with IOMMU_CACHE. One 64 KB buffer at IOVA 0x10000000. Nothing is sent to the DSP here
 * (22b's attach will): the bank is set, read back, its FSR read after 2 s, and put back exactly as C2's teardown that
 * 17i proved (SMR VALID off, S2CR as found, SCTLR 0, TLBIASID + TLBSYNC, FSR, TTBR0 / TCR / TCR2 / MAIR0 0; CBAR /
 * CBA2R left as set: the hypervisor refuses a stage-2 CBAR from EL1). Each teardown write named first.
 * FastRPC's address rule (for 22b): kaanapali_soc_data.sid_pos = 56 (fastrpc.c) -- the session's SID (the cb's reg,
 * 3) goes into bits 56+ of every address the DSP is given (fastrpc_sid_offset), NOT bit 32 as q6apm's audio.
 */
#define FRPC_IOVA               0x10000000ull
#define FRPC_ASID               (fx.bank)       /* FIX-682: the bank, as C2_ASID; 8 as before */
#define FRPC_SID_POS            56u
#define FRPC_SESSION            3u

static struct {
	vm_offset_t smmu, cb, tables, buf;
	uint32_t smr, bank, page, npage, ncb, found_smr[2], found_s2cr[2], found_cbar;
	struct ufs_census census;
	bool live;
} fx;

static void
fx_twr(const char *reg, uint32_t off, uint32_t val, bool bank)
{
	vm_offset_t a = (bank ? fx.cb : fx.smmu) + off;

	say("frpc: teardown: %s %s+%#x (%#llx) = %#x\n", reg, bank ? "bank" : "GR0", off,
	    0x15000000ull + (uint64_t)(a - fx.smmu), val);
	wr(a, val);
}

static void
fx_tlb_sync(void)
{
	wr(fx.cb + 0x610, FRPC_ASID);
	wr(fx.cb + 0x7f0, 0);
	for (int i = 0; i < 1000 && (rd(fx.cb + 0x7f4) & 1); i++) {
		delay_for_interval(10, NSEC_PER_USEC);
	}
}

static bool
fx_setup(void)
{
	uint32_t id0, id1, nsmr, ncb;
	uint64_t *l1, *l2, *l3, pa1, pa2, pa3;
	bool fsmr, fcb;

	fx.smr = 11;
	fx.bank = 8;
	fsmr = PE_parse_boot_argn("icefrpc_smr", &fx.smr, sizeof(fx.smr));
	fcb = PE_parse_boot_argn("icefrpc_cb", &fx.bank, sizeof(fx.bank));
	fx.smmu = ml_io_map(0x15000000UL, 0x100000UL);         /* (kept: the SMMU's registers, as c2_setup) */
	if (fx.smmu == 0) {
		return false;
	}
	id0 = rd(fx.smmu + 0x20);
	id1 = rd(fx.smmu + 0x24);
	nsmr = id0 & 0xff;
	ncb = id1 & 0xff;
	fx.page = (id1 >> 31) ? 0x10000 : 0x1000;
	fx.npage = 1u << (((id1 >> 28) & 7) + 1);
	if (!adsp_smmu_pick(fx.smmu, nsmr, ncb, fx.page, fx.npage, fsmr, fcb, &fx.smr, &fx.bank)) {
		say("frpc: slots: no free SMR pair or bank (%u SMRs, %u banks): nothing written\n", nsmr, ncb);
		return false;
	}
	say("frpc: slots: SMR %u/%u (%s), bank %u (%s), ASID %u\n", fx.smr, fx.smr + 1, fsmr ? "icefrpc_smr" : fx.smr == 11 ?
	    "default" : "first free pair, 11/12 taken", fx.bank, fcb ? "icefrpc_cb" : fx.bank == 8 ? "default" :
	    "first free, 8 taken", FRPC_ASID);
	/* (FIX-682: C2 picks its own slots now; only a live C2's are refused here -- the hardware shows them taken anyway) */
	if (fx.smr + 1 >= nsmr || fx.bank >= ncb || fx.npage * fx.page + (fx.bank + 1) * fx.page > 0x100000 ||
	    (c2.live && ((fx.smr <= c2.smr + 1 && fx.smr + 1 >= c2.smr) || fx.bank == c2.bank))) {
		say("frpc: SMR %u / bank %u out of range or a live C2's: nothing written\n", fx.smr, fx.bank);
		return false;
	}
	fx.cb = fx.smmu + fx.npage * fx.page + fx.bank * fx.page;
	for (int k = 0; k < 2; k++) {
		fx.found_smr[k] = rd(fx.smmu + 0x800 + 4 * (fx.smr + k));
		fx.found_s2cr[k] = rd(fx.smmu + 0xc00 + 4 * (fx.smr + k));
	}
	fx.found_cbar = rd(fx.smmu + fx.page + 4 * fx.bank);
	for (uint32_t i = 0; i < nsmr && i < 128; i++) {
		uint32_t smr = rd(fx.smmu + 0x800 + 4 * i), s2cr = rd(fx.smmu + 0xc00 + 4 * i), id = smr & 0xffff,
		    mask = (smr >> 16) & 0x7fff;

		if ((smr >> 31) && ((s2cr >> 16) & 3) == 0 && (s2cr & 0xff) == fx.bank) {
			say("frpc: bank %u is routed by SMR %u: nothing written\n", fx.bank, i);
			return false;
		}
		if ((smr >> 31) && (((0x1003u ^ id) & ~mask & 0x7fff) == 0 || ((0x1043u ^ id) & ~mask & 0x7fff) == 0)) {
			say("frpc: stream 0x1003 / 0x1043 already matched by SMR %u (%#x): nothing written\n", i, smr);
			return false;
		}
	}
	if ((fx.found_smr[0] >> 31) || (fx.found_smr[1] >> 31) || (rd(fx.cb) & 1) || (fx.found_cbar != 0 &&
	    fx.found_cbar != C2_CBAR)) {
		say("frpc: SMR %u %#x / %u %#x, bank %u SCTLR %#x CBAR %#x: not free: nothing written\n", fx.smr,
		    fx.found_smr[0], fx.smr + 1, fx.found_smr[1], fx.bank, rd(fx.cb), fx.found_cbar);
		return false;
	}
	fx.ncb = ncb;
	if (!ufs_census(fx.smmu, fx.page, fx.npage, ncb, "frpc", "before", &fx.census, false)) {
		return false;
	}
	if (kmem_alloc(kernel_map, &fx.tables, C2_TABLES_SIZE, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) !=
	    KERN_SUCCESS || kmem_alloc(kernel_map, &fx.buf, C2_BUF_SIZE, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
	    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		say("frpc: no memory\n");
		return false;
	}
	l1 = (uint64_t *)fx.tables;
	l2 = (uint64_t *)(fx.tables + 0x1000);
	l3 = (uint64_t *)(fx.tables + 0x2000);
	pa1 = kvtophys(fx.tables);
	pa2 = kvtophys(fx.tables + 0x1000);
	pa3 = kvtophys(fx.tables + 0x2000);
	l1[(FRPC_IOVA >> 30) & 0x1ff] = pa2 | 3;
	l2[(FRPC_IOVA >> 21) & 0x1ff] = pa3 | 3;
	for (uint32_t i = 0; i < C2_BUF_SIZE / 0x1000; i++) {
		uint64_t pa = kvtophys(fx.buf + i * 0x1000);

		/* page | AF | inner shareable | read/write | AttrIndx 1 (WBRWA: dma-coherent) | nG | XN */
		l3[((FRPC_IOVA >> 12) & 0x1ff) + i] = (pa & 0xfffffffff000ull) | 3 | 1ull << 10 | 3ull << 8 | 1ull << 6 |
		    1ull << 2 | 1ull << 11 | 3ull << 53;
	}
	c2_clean(fx.tables, C2_TABLES_SIZE);
	c2_clean(fx.buf, C2_BUF_SIZE);
	say("frpc: tables at %#llx / %#llx / %#llx, buffer 64 KB at IOVA %#llx (first page %#llx); the DSP would be given "
	    "IOVA | %u << %u = %#llx (fastrpc.c kaanapali sid_pos)\n", pa1, pa2, pa3, FRPC_IOVA, kvtophys(fx.buf),
	    FRPC_SESSION, FRPC_SID_POS, FRPC_IOVA | (uint64_t)FRPC_SESSION << FRPC_SID_POS);
	wr(fx.smmu + fx.page + 0x800 + 4 * fx.bank, 1);
	wr(fx.smmu + fx.page + 4 * fx.bank, C2_CBAR);
	if (rd(fx.smmu + fx.page + 4 * fx.bank) != C2_CBAR) {           /* FIX-682: as c2_setup */
		say("frpc: bank %u CBAR reads %#x after the write: not ours: nothing routed\n", fx.bank,
		    rd(fx.smmu + fx.page + 4 * fx.bank));
		return false;
	}
	wr(fx.cb + 0x10, 2);
	wr(fx.cb + 0x20, (uint32_t)pa1);
	wr(fx.cb + 0x24, (uint32_t)(pa1 >> 32) | FRPC_ASID << 16);
	wr(fx.cb + 0x30, 1u << 23 | 0u << 14 | 3u << 12 | 1u << 10 | 1u << 8 | 32u);
	wr(fx.cb + 0x38, 0x44u | 0xffu << 8 | 0x04u << 16 | 0xf4u << 24);
	wr(fx.cb + 0x3c, 0);
	fx_tlb_sync();
	wr(fx.cb + 0x58, rd(fx.cb + 0x58));
	wr(fx.cb, 1u << 5 | 1u << 2 | 1u << 1 | 1u << 0 | 1u << 12);
	settle();
	/* SMR-READBACK: read back, else the next free pair */
	{
		static const uint32_t want[2] = { 1u << 31 | 0x80u << 16 | 0x1003, 1u << 31 | 0x20u << 16 | 0x1043 };

		if (!adsp_smr_pair_set("frpc", fx.smmu, nsmr, fx.bank, want, fsmr, &fx.smr, fx.found_smr, fx.found_s2cr)) {
			fx.live = true;
			fx_teardown();
			return false;
		}
	}
	fx.live = true;
	say("frpc: SMMU SET: SMR %u = %#x, SMR %u = %#x, S2CR %#x %#x; bank %u CBAR %#x SCTLR %#x TCR %#x TTBR0 %#x_%08x "
	    "FSR %#x\n", fx.smr, rd(fx.smmu + 0x800 + 4 * fx.smr), fx.smr + 1, rd(fx.smmu + 0x800 + 4 * (fx.smr + 1)),
	    rd(fx.smmu + 0xc00 + 4 * fx.smr), rd(fx.smmu + 0xc00 + 4 * (fx.smr + 1)), fx.bank,
	    rd(fx.smmu + fx.page + 4 * fx.bank), rd(fx.cb), rd(fx.cb + 0x30), rd(fx.cb + 0x24), rd(fx.cb + 0x20),
	    rd(fx.cb + 0x58));
	return true;
}

static void
fx_teardown(void)
{
	if (!fx.live) {
		return;
	}
	say("frpc: before the teardown: bank %u FSR %#x FAR %#x_%08x FSYNR0 %#x\n", fx.bank, rd(fx.cb + 0x58),
	    rd(fx.cb + 0x64), rd(fx.cb + 0x60), rd(fx.cb + 0x68));
	fx_twr("SMR (VALID off)", 0x800 + 4 * fx.smr, fx.found_smr[0], false);
	fx_twr("SMR (VALID off)", 0x800 + 4 * (fx.smr + 1), fx.found_smr[1], false);
	settle();
	fx_twr("S2CR (as found)", 0xc00 + 4 * fx.smr, fx.found_s2cr[0], false);
	fx_twr("S2CR (as found)", 0xc00 + 4 * (fx.smr + 1), fx.found_s2cr[1], false);
	settle();
	fx_twr("SCTLR (M off)", 0x0, 0, true);
	settle();
	say("frpc: teardown: bank %u TLBIASID %u + TLBSYNC\n", fx.bank, FRPC_ASID);
	fx_tlb_sync();
	fx_twr("FSR (clear)", 0x58, rd(fx.cb + 0x58), true);
	fx_twr("TTBR0 low", 0x20, 0, true);
	fx_twr("TTBR0 high", 0x24, 0, true);
	fx_twr("TCR", 0x30, 0, true);
	fx_twr("TCR2", 0x10, 0, true);
	fx_twr("MAIR0", 0x38, 0, true);
	settle();
	fx.live = false;
	say("frpc: SMMU PUT BACK: SMR %u = %#x, SMR %u = %#x, S2CR %#x %#x, bank %u SCTLR %#x; CBAR %#x CBA2R %#x left as "
	    "set (unrouted, M off)\n", fx.smr, rd(fx.smmu + 0x800 + 4 * fx.smr), fx.smr + 1,
	    rd(fx.smmu + 0x800 + 4 * (fx.smr + 1)), rd(fx.smmu + 0xc00 + 4 * fx.smr), rd(fx.smmu + 0xc00 + 4 * (fx.smr + 1)),
	    fx.bank, rd(fx.cb), rd(fx.smmu + fx.page + 4 * fx.bank), rd(fx.smmu + fx.page + 0x800 + 4 * fx.bank));
	(void)ufs_census(fx.smmu, fx.page, fx.npage, fx.ncb, "frpc", "after", &fx.census, true);
}

/*
 * ---- 22b / 22c: FastRPC on "fastrpcglink-apps-dsp" (icefrpc=2 / 3) ------------------------------------------------------
 * One invoke = fastrpc.c's fastrpc_get_args + fastrpc_invoke_send for buffers inline in one 4 KB page of 22a's buffer
 * (page `slot`): metadata = nscalars x {remote_buf pv/len 16, invoke_buf num/pgidx 8, phy_page addr/size 16}, the fd
 * list (16 x 8), the crc list (64 x 4), 4 bytes; the buffers from ALIGN(metadata, 128), each at a 128 boundary
 * (zero-length ones take no room); pv = our kernel address of the buffer, phy_page = its page's DSP address
 * (IOVA | 3 << 56, kaanapali's sid_pos) and page count. The message (40 bytes) {client_id, tid, ctx = (index << 8) |
 * (sequence << 16) | pd 2 (SENSORS_PD), handle, sc, addr = the page's DSP address, size 4096}; the answer
 * fastrpc_invoke_rsp {ctx, retval}. Buffers are QAIC-marshalled as libhexagonrpc / the quic fastrpc stubs do: the
 * primitive in-words in the first in-buffer, sequences after; the primitive outs in the first out-buffer.
 *   22b (icefrpc=2): + fastrpc_init_attach(SENSORS_PD): handle 1 (FASTRPC_INIT_HANDLE), method 0 (INIT_ATTACH), in
 *       {client_id 1}, sent with client_id 0 (kernel); at the end INIT_RELEASE (method 1, in {client_id}).
 *   22c (icefrpc=3): + the reverse tunnel probe (hexagonrpcd's listener, GPL -- followed, not copied): adsp_listener
 *       (static handle 3) init2 (method 3, no args), then next2 (method 4: in ret_rctx, ret_res, ret_outbufs[0];
 *       out rctx, handle, sc, inbufs_len, inbufs[1024]) up to icefrpc_reqs (8) times / 20 s: each request the DSP
 *       makes of us (apps_std file calls: the sensor registry / config files it wants) is LOGGED (handle, method,
 *       in/out counts, its in-buffers as text) and answered "failed" (ret_res -1): no file is served yet (22c2).
 * Refusals: 22b only after 22a's bank is set and the channel is open both ways; 22c only after the attach answered 0.
 * If an invoke stays unanswered (next2 waits for the DSP by design), the bank is LEFT SET at the end (the DSP may
 * still write its answer into the buffer: never into an unrouted stream) -- logged.
 */
#define FRPC_RMID_ATTACH        0u
#define FRPC_RMID_RELEASE       1u
#define FRPC_PD_SENSORS         2u
#define FRPC_HANDLE_INIT        1u
#define FRPC_HANDLE_LISTENER    3u

static volatile uint64_t frpc_rsp_ctx;
static volatile int32_t frpc_rsp_ret;
static volatile uint32_t frpc_rsp_seq;
static uint32_t frpc_seq;
static bool frpc_outstanding;

/* Track B3 (QcomQshSensors PR #3, off-switch icefrpc_ring=0, default 1): lock-free 16-slot atomic FastRPC RX ring
 * + thread_wakeup() so concurrent GLINK RX bursts never overwrite an unread response or block the GLINK pump. */
#define FRPC_RX_SLOTS           16u
struct frpc_rx_ring {
	struct {
		uint64_t ctx;
		int32_t ret;
	} slot[FRPC_RX_SLOTS];
	uint32_t head;
	uint32_t tail;
	uint32_t dropped;
	uint32_t stray;
};
static struct frpc_rx_ring *frpc_ring;  /* heap-allocated on first invoke (zero static __DATA) */

static bool
frpc_ring_enabled(void)
{
	uint32_t on = 1u;

	(void)PE_parse_boot_argn("icefrpc_ring", &on, sizeof(on));
	return on != 0u;
}

static struct frpc_rx_ring *
frpc_ring_get(void)
{
	struct frpc_rx_ring *r = __atomic_load_n(&frpc_ring, __ATOMIC_ACQUIRE);

	if (r != NULL || !frpc_ring_enabled()) {
		return r;
	}
	struct frpc_rx_ring *n = kalloc_data(sizeof(*n), Z_WAITOK | Z_ZERO);
	if (n == NULL) {
		return NULL;
	}
	struct frpc_rx_ring *expected = NULL;
	if (!__atomic_compare_exchange_n(&frpc_ring, &expected, n, false, __ATOMIC_RELEASE, __ATOMIC_ACQUIRE)) {
		kfree_data(n, sizeof(*n));
		return expected;
	}
	return n;
}

static void
frpc_rx(const uint8_t *p, uint32_t len)
{
	if (len < 12) {
		say("frpc: < %u bytes (too short for an answer)\n", len);
		return;
	}
	const uint64_t ctx = (uint64_t)le32(p) | (uint64_t)le32(p + 4) << 32;
	const int32_t ret = (int32_t)le32(p + 8);
	struct frpc_rx_ring *r = __atomic_load_n(&frpc_ring, __ATOMIC_ACQUIRE);

	if (r != NULL) {
		const uint32_t head = __atomic_load_n(&r->head, __ATOMIC_RELAXED);
		const uint32_t tail = __atomic_load_n(&r->tail, __ATOMIC_ACQUIRE);
		if ((uint32_t)(head - tail) < FRPC_RX_SLOTS) {
			r->slot[head & (FRPC_RX_SLOTS - 1u)].ctx = ctx;
			r->slot[head & (FRPC_RX_SLOTS - 1u)].ret = ret;
			__atomic_store_n(&r->head, head + 1u, __ATOMIC_RELEASE);
		} else {
			__atomic_fetch_add(&r->dropped, 1u, __ATOMIC_RELAXED);
		}
	}
	__atomic_store_n(&frpc_rsp_ctx, ctx, __ATOMIC_RELEASE);
	__atomic_store_n(&frpc_rsp_ret, ret, __ATOMIC_RELEASE);
	__atomic_fetch_add(&frpc_rsp_seq, 1u, __ATOMIC_RELEASE);
	thread_wakeup((event_t)(uintptr_t)&frpc_rsp_seq);
}

struct frpc_buf {
	void *ptr;
	uint32_t len;
};

static unsigned frpc_span = 1;         /* pages an invoke's buffer may take from its slot (22f: next2 takes 10) */

/* one invoke; returns the DSP's retval, or INT32_MIN if no answer in wait_ms (then *outstanding) */
static int32_t
frpc_invoke(struct gchan *ch, uint32_t client_id, uint32_t handle, uint32_t method, struct frpc_buf *in, unsigned nin,
    struct frpc_buf *out, unsigned nout, unsigned slot, uint32_t wait_ms, const char *what)
{
	const unsigned n = nin + nout;
	vm_offset_t va = fx.buf + (vm_offset_t)slot * 0x1000;
	uint64_t dsp = (FRPC_IOVA + (uint64_t)slot * 0x1000) | (uint64_t)FRPC_SESSION << FRPC_SID_POS, ctx, t0;
	uint32_t meta = 40 * n + 8 * 16 + 4 * 64 + 4, off = (meta + 127) & ~127u, seq, sc, w[10];
	uint8_t *b = (uint8_t *)va;
	const uint32_t span = frpc_span * 0x1000u;

	if (n > 8) {
		return INT32_MIN;
	}
	bzero(b, span);
	for (unsigned i = 0; i < n; i++) {
		struct frpc_buf *x = i < nin ? &in[i] : &out[i - nin];
		uint64_t pv = 0, page = 0, pages = 0;

		if (x->len != 0) {
			off = (off + 127) & ~127u;
			if (off + x->len > span) {
				say("frpc: %s: the buffers do not fit its pages: not sent\n", what);
				return INT32_MIN;
			}
			pv = va + off;
			page = (dsp + off) & ~0xfffull;
			pages = (((dsp + off + x->len - 1) & ~0xfffull) - page) / 0x1000 + 1;
			if (i < nin) {
				memcpy(b + off, x->ptr, x->len);
			}
			off += x->len;
		}
		memcpy(b + 16 * i, &pv, 8);                                     /* remote_buf pv, len */
		*(uint64_t *)(void *)(b + 16 * i + 8) = x->len;
		*(uint32_t *)(void *)(b + 16 * n + 8 * i) = x->len ? 1 : 0;     /* invoke_buf num, pgidx */
		*(uint32_t *)(void *)(b + 16 * n + 8 * i + 4) = i;
		*(uint64_t *)(void *)(b + 24 * n + 16 * i) = page;              /* phy_page addr, size */
		*(uint64_t *)(void *)(b + 24 * n + 16 * i + 8) = pages * 0x1000;
	}
	c2_clean(va, span);
	frpc_seq++;
	ctx = (uint64_t)((slot + 1) & 0xff) << 8 | (uint64_t)frpc_seq << 16 | FRPC_PD_SENSORS;
	sc = (method & 0x1f) << 24 | (nin & 0xff) << 16 | (nout & 0xff) << 8;
	w[0] = client_id;
	w[1] = 1001;                                                            /* tid */
	w[2] = (uint32_t)ctx;
	w[3] = (uint32_t)(ctx >> 32);
	w[4] = handle;
	w[5] = sc;
	w[6] = (uint32_t)dsp;
	w[7] = (uint32_t)(dsp >> 32);
	w[8] = (off + 0xfffu) & ~0xfffu;      /* roundup(msg_sz, PAGE_SIZE) */
	w[9] = 0;
	struct frpc_rx_ring *ring = frpc_ring_get();
	if (ring != NULL) {
		const uint32_t head = __atomic_load_n(&ring->head, __ATOMIC_ACQUIRE);
		const uint32_t tail = __atomic_load_n(&ring->tail, __ATOMIC_RELAXED);
		if (tail != head) {
			__atomic_fetch_add(&ring->stray, (uint32_t)(head - tail), __ATOMIC_RELAXED);
			__atomic_store_n(&ring->tail, head, __ATOMIC_RELEASE);
		}
	}
	seq = __atomic_load_n(&frpc_rsp_seq, __ATOMIC_ACQUIRE);
	/* S12-014: the adsp_listener pairs (every few ms, ~330 pairs per boot) are family 0x100's; every other call prints */
	const bool listener = hakios_icequiet(0x100u) && strncmp(what, "adsp_listener", 13) == 0;

	if (!listener) {
		say("frpc: > %s: handle %u sc %#x (method %u, %u in, %u out), ctx %#llx, buffer %#llx, %u bytes used\n", what,
		    handle, sc, method, nin, nout, ctx, dsp, off);
	}
	if (!g_tx_data(ch, w, sizeof(w))) {
		say("frpc: %s: NOT SENT\n", what);
		return INT32_MIN;
	}
	frpc_outstanding = true;
	for (t0 = now_us(); now_us() - t0 < (uint64_t)wait_ms * 1000ull && !g_broken && !adsp_stop_req;) {
		bool got = false;
		uint64_t got_ctx = 0;
		int32_t got_ret = 0;

		g_pump();
		if (ring != NULL) {
			const uint32_t tail = __atomic_load_n(&ring->tail, __ATOMIC_RELAXED);
			const uint32_t head = __atomic_load_n(&ring->head, __ATOMIC_ACQUIRE);
			if (tail != head) {
				got_ctx = ring->slot[tail & (FRPC_RX_SLOTS - 1u)].ctx;
				got_ret = ring->slot[tail & (FRPC_RX_SLOTS - 1u)].ret;
				__atomic_store_n(&ring->tail, tail + 1u, __ATOMIC_RELEASE);
				got = true;
			}
		} else {
			const uint32_t cur_seq = __atomic_load_n(&frpc_rsp_seq, __ATOMIC_ACQUIRE);
			if (cur_seq != seq) {
				seq = cur_seq;
				got_ctx = __atomic_load_n(&frpc_rsp_ctx, __ATOMIC_ACQUIRE);
				got_ret = __atomic_load_n(&frpc_rsp_ret, __ATOMIC_ACQUIRE);
				got = true;
			}
		}
		if (got) {
			if (got_ctx != ctx) {
				say("frpc: < an answer for ctx %#llx (not ours %#llx), retval %d\n", got_ctx, ctx, got_ret);
				continue;
			}
			frpc_outstanding = false;
			c2_clean(va, span);
			off = (meta + 127) & ~127u;
			for (unsigned i = 0; i < n; i++) {
				struct frpc_buf *x = i < nin ? &in[i] : &out[i - nin];

				if (x->len != 0) {
					off = (off + 127) & ~127u;
					if (i >= nin) {
						memcpy(x->ptr, b + off, x->len);
					}
					off += x->len;
				}
			}
			if (!listener) {
				say("frpc: < %s: retval %d after %llu ms\n", what, got_ret, (now_us() - t0) / 1000);
			}
			return got_ret;
		}
		sleep_ms(1);
	}
	say("frpc: %s: NO ANSWER in %u ms (left outstanding)\n", what, wait_ms);
	return INT32_MIN;
}

static struct gchan *
frpc_channel(void)
{
	for (unsigned i = 0; i < g_nchan; i++) {
		if (strcmp(g_chan[i].name, "fastrpcglink-apps-dsp") == 0 && !g_chan[i].closed && g_chan[i].offered &&
		    g_chan[i].open_acked) {
			return &g_chan[i];
		}
	}
	return NULL;
}

/*
 * 22c2 (icefrpc=3): hexagonrpcd's start_reverse_tunnel order (22c1 skipped the register step and next2 got no request
 * in 8 s): remotectl_open("adsp_default_listener") on the DSP (static handle 0, method 0: in {name_len, err_len},
 * name; out {handle, dlerr}, err[256]) -> adsp_default_listener_register (that handle, method 0, no args) -> the
 * listener's init2 -> next2 loop. The DSP's requests come encoded as in-buffers ({u32 size, pad to 8, data} each,
 * iobuffer.c) and are answered through next2's ret_outbufs in the same encoding. Ours:
 *   handle 0 (our apps_remotectl), method 0 open(name): "apps_std" -> handle 1, "apps_mem" -> handle 2, else dlerr -1;
 *   method 1 close: ok. Handle 1 (apps_std: the DSP's file calls) and 2 (apps_mem): LOGGED (method, in-buffers as text
 *   -- the file names) and answered failed (result -1, empty out-buffers); no file is served yet (22c3).
 */
static uint32_t
frpc_enc(uint8_t *o, uint32_t room, const void *const *p, const uint32_t *s, unsigned n)
{
	uint32_t at = 0;

	for (unsigned i = 0; i < n; i++) {
		if (at + 4 > room) {
			return 0;
		}
		*(uint32_t *)(void *)(o + at) = s[i];
		at += 4;
		if (s[i] != 0) {
			at = (at + 7) & ~7u;
			if (at + s[i] > room) {
				return 0;
			}
			memcpy(o + at, p[i], s[i]);
			at += s[i];
		}
	}
	return at;
}

/* the in-buffers of a request: up to 8, pointers into buf */
static unsigned
frpc_dec(const uint8_t *buf, uint32_t len, unsigned want, const uint8_t **p, uint32_t *s)
{
	uint32_t at = 0;
	unsigned n = 0;

	while (n < want && n < 8 && at + 4 <= len) {
		s[n] = le32(buf + at);
		at += 4;
		if (s[n] != 0) {
			at = (at + 7) & ~7u;
			if (at + s[n] > len) {
				break;
			}
		}
		p[n] = buf + at;
		at += s[n];
		n++;
	}
	return n;
}

/*
 * ---- 22c3: apps_std served read-only (icefrpc=3 with icefrpc_serve=1) ------------------------------------------------
 * The behaviour of hexagonrpcd's apps_std.c / rpcd_builder.c (GPL: followed, not copied) over a tree in the root
 * image, icefrpc_root (default /usr/share/iceland/qcom = iceland-firmware's usr/share/qcom/kaanapali/OnePlus/iceland
 * sensors / odm / socinfo, packed into md1 by the userland build). The DSP's names map as hexagonrpcd's virtual tree:
 *   /vendor/etc/sensors/config/X -> R/sensors/config/X, /vendor/etc/sensors/sns_reg_config -> R/sensors/sns_reg.conf,
 *   /mnt/vendor/persist/sensors/registry/registry/X and /persist/... -> R/sensors/registry/X, /odm/etc/sensor/X ->
 *   R/odm/sensor/X, /sys/devices/soc0/X -> R/socinfo/X, /vendor/etc/acdbdata/X -> R/acdb/X, /usr/lib/qcom/adsp/X and
 *   ADSP_LIBRARY_PATH's relative names -> R/dsp/adsp/X; anything else, ".." or a write mode: refused.
 * Methods (apps_std IDL ids): 19 fopen_with_env (env, delim, name, mode -> fd), 4 fread (fd, size -> written, eof,
 * data; at most FRPC_READ_MAX per answer, the DSP reads on), 9 fseek (fd, offset, whence 0/1/2), 3 fclose, 31 stat
 * (name -> 96 bytes: tsz, dev, ino, mode, nlink, rdev, size, times); every other method: AEE_EUNSUPPORTED (20).
 * Errors: AEE_EFAILED (1), AEE_EBADPARM (14). Files are opened per call (vnode_open / vn_rdwr / vnode_close, kernel
 * context, FREAD only); nothing is ever written. One line per open / stat (name, mapped path, result).
 */
#define FRPC_READ_MAX           32768u
#define AEE_EFAILED             1u
#define AEE_EBADPARM            14u
#define AEE_EUNSUPPORTED        20u
static char frpc_root[96] = "/redwood/usr/share/iceland/qcom";      /* (md1 is mounted on /redwood) */
/* the ADSP service's FastRPC (iceadsp_frpc_serve): served and kept attached whatever the kit's boot-args say */
static bool frpc_serve_forced, frpc_keep_forced;

/* a file of the root that iceadsp_image() holds (the delivery's pack), before the volume is asked */
static bool
frpc_mem_file(const char *path, const uint8_t **p, uint64_t *len)
{
	size_t n = strlen(frpc_root);

	return strncmp(path, frpc_root, n) == 0 && path[n] == '/' && iceadsp_image(path + n + 1, p, len);
}
static struct {
	char path[200];
	uint64_t pos, size;
	bool used;
} frpc_fd[24];
static unsigned frpc_opens, frpc_open_fails, frpc_reads, frpc_bytes;

static bool
frpc_map(const char *env, const char *name, char *out, size_t room)
{
	static const struct {
		const char *dsp, *ours;
	} m[] = {
		{ "/vendor/etc/sensors/config/", "/sensors/config/" }, { "/vendor/etc/sensors/sns_reg_config", "/sensors/sns_reg.conf" },
		{ "/mnt/vendor/persist/sensors/registry/registry/", "/sensors/registry/" },
		{ "/persist/sensors/registry/registry/", "/sensors/registry/" }, { "/odm/etc/sensor/", "/odm/sensor/" },
		{ "/sys/devices/soc0/", "/socinfo/" }, { "/vendor/etc/acdbdata/", "/acdb/" }, { "/usr/lib/qcom/adsp/", "/dsp/adsp/" },
	};

	for (const char *c = name; *c != 0; c++) {
		if (c[0] == '.' && c[1] == '.') {
			return false;
		}
	}
	if (name[0] != '/') {
		if (env == NULL || strcmp(env, "ADSP_LIBRARY_PATH") != 0) {
			return false;
		}
		return (size_t)snprintf(out, room, "%s/dsp/adsp/%s", frpc_root, name) < room;
	}
	for (size_t i = 0; i < sizeof(m) / sizeof(m[0]); i++) {
		size_t n = strlen(m[i].dsp);

		if (strncmp(name, m[i].dsp, n) == 0) {
			return (size_t)snprintf(out, room, "%s%s%s", frpc_root, m[i].ours, name + n) < room;
		}
	}
	return false;
}

/* the size (and whether it is a directory) of a file of the root image; false if it is not there */
static bool
frpc_stat_path(const char *path, uint64_t *size, bool *dir)
{
	vfs_context_t ctx = vfs_context_kernel();
	vnode_t vp = NULLVP;
	struct vnode_attr va;
	bool ok;
	const uint8_t *mem = NULL;
	uint64_t mem_len = 0;

	if (frpc_mem_file(path, &mem, &mem_len)) {
		*size = mem_len;
		*dir = false;
		return true;
	}
	if (vnode_lookup(path, 0, &vp, ctx) != 0) {
		return false;
	}
	VATTR_INIT(&va);
	VATTR_WANTED(&va, va_data_size);
	ok = vnode_getattr(vp, &va, ctx) == 0;
	*size = ok ? va.va_data_size : 0;
	*dir = vnode_isdir(vp);
	vnode_put(vp);
	return ok;
}

static int
frpc_read_path(const char *path, uint64_t off, void *buf, uint32_t len, uint32_t *got)
{
	vfs_context_t ctx = vfs_context_kernel();
	vnode_t vp = NULLVP;
	int resid = 0, e;
	const uint8_t *mem = NULL;
	uint64_t mem_len = 0;

	*got = 0;
	if (frpc_mem_file(path, &mem, &mem_len)) {
		if (off < mem_len) {
			*got = (uint32_t)LESSER((uint64_t)len, mem_len - off);
			memcpy(buf, mem + off, *got);
		}
		return 0;
	}
	if ((e = vnode_open(path, FREAD, 0, 0, &vp, ctx)) != 0) {
		return e;
	}
	e = vn_rdwr(UIO_READ, vp, (caddr_t)buf, (int)len, (off_t)off, UIO_SYSSPACE, 0, vfs_context_ucred(ctx),
	    &resid, vfs_context_proc(ctx));
	(void)vnode_close(vp, FREAD, ctx);
	if (e == 0) {
		*got = len - (uint32_t)resid;
	}
	return e;
}

/* one apps_std call: *res = its result, out-buffers encoded into enc; returns the encoded length */
static uint32_t
frpc_apps_std(uint32_t method, const uint8_t *const *p, const uint32_t *s, unsigned got, unsigned nout, uint32_t *res,
    uint8_t *enc, uint32_t room)
{
	static uint8_t data[FRPC_READ_MAX] __attribute__((section("__BOOTDATA,__icekeep")));   /* SIZE1 R6 */
	uint32_t po[24];
	const void *pp[4] = { po, data, NULL, NULL };
	uint32_t sz[4] = { 0, 0, 0, 0 };

	bzero(po, sizeof(po));
	*res = AEE_EUNSUPPORTED;
	if (method == 19 && got >= 5) {                         /* fopen_with_env(env, delim, name, mode) -> fd */
		char env[40], name[200], mode[8], path[300];
		uint64_t size = 0;
		bool dir = false;
		unsigned f;

		strlcpy(env, (const char *)p[1], LESSER(sizeof(env), (size_t)s[1] + 1));
		strlcpy(name, (const char *)p[3], LESSER(sizeof(name), (size_t)s[3] + 1));
		strlcpy(mode, (const char *)p[4], LESSER(sizeof(mode), (size_t)s[4] + 1));
		sz[0] = 4;
		if (mode[0] == 'w' || mode[0] == 'a' || strchr(mode, '+') != NULL) {
			*res = AEE_EUNSUPPORTED;
			say("frpc: 22c3: fopen(\"%s\", \"%s\"): a WRITE -- refused (nothing is written)\n", name, mode);
		} else if (!frpc_map(env, name, path, sizeof(path))) {
			*res = AEE_EBADPARM;
			say("frpc: 22c3: fopen(\"%s\" via %s): not in our tree -- refused\n", name, env);
		} else if (!frpc_stat_path(path, &size, &dir) || dir) {
			*res = AEE_EFAILED;
			frpc_open_fails++;
			say("frpc: 22c3: fopen(\"%s\") -> %s: %s\n", name, path, dir ? "a directory" : "NOT THERE");
		} else {
			for (f = 0; f < 24 && frpc_fd[f].used; f++) {
			}
			if (f == 24) {
				*res = AEE_EFAILED;
			} else {
				strlcpy(frpc_fd[f].path, path, sizeof(frpc_fd[f].path));
				frpc_fd[f].pos = 0;
				frpc_fd[f].size = size;
				frpc_fd[f].used = true;
				po[0] = f + 1;
				*res = 0;
				frpc_opens++;
				say("frpc: 22c3: fopen(\"%s\") -> %s: fd %u, %llu bytes\n", name, path, f + 1, size);
			}
		}
	} else if (method == 4 && got >= 1 && s[0] >= 8) {      /* fread(fd, size) -> written, eof, data */
		uint32_t fd = le32(p[0]) - 1, want = le32(p[0] + 4), n = 0;

		/*
		 * 22f: as hexagonrpcd (alloc_outbufs4 + apps_std_fread): the data out-buffer is ALWAYS as long as the DSP asked
		 * (zero after what was read), written = the bytes read, eof = written < asked. 22c3-22e answered with only the
		 * bytes read (capped at 1536) and the DSP never went on from the lists.
		 */
		sz[0] = 8;
		bzero(data, LESSER(want, (uint32_t)sizeof(data)));
		if (want > sizeof(data)) {
			*res = AEE_EFAILED;
			say("frpc: 22c3: fread of %u bytes: more than our %u -- failed\n", want, (uint32_t)sizeof(data));
		} else if (fd >= 24 || !frpc_fd[fd].used) {
			*res = AEE_EFAILED;
		} else {
			if (frpc_read_path(frpc_fd[fd].path, frpc_fd[fd].pos, data, want, &n) != 0) {
				*res = AEE_EFAILED;
			} else {
				frpc_fd[fd].pos += n;
				po[0] = n;
				po[1] = n < want ? 1 : 0;
				sz[1] = want;
				*res = 0;
				frpc_reads++;
				frpc_bytes += n;
			}
		}
	} else if (method == 9 && got >= 1 && s[0] >= 12) {     /* fseek(fd, offset, whence) */
		uint32_t fd = le32(p[0]) - 1, whence = le32(p[0] + 8);
		int64_t off = (int32_t)le32(p[0] + 4), base;

		if (fd >= 24 || !frpc_fd[fd].used || whence > 2) {
			*res = AEE_EFAILED;
		} else {
			base = whence == 0 ? 0 : whence == 1 ? (int64_t)frpc_fd[fd].pos : (int64_t)frpc_fd[fd].size;
			*res = base + off < 0 ? AEE_EFAILED : 0;
			if (*res == 0) {
				frpc_fd[fd].pos = (uint64_t)(base + off);
			}
		}
	} else if (method == 3 && got >= 1 && s[0] >= 4) {      /* fclose(fd) */
		uint32_t fd = le32(p[0]) - 1;

		*res = fd < 24 && frpc_fd[fd].used ? 0 : AEE_EFAILED;
		if (fd < 24) {
			frpc_fd[fd].used = false;
		}
	} else if (method == 31 && got >= 2) {                  /* stat(name) -> 96 bytes */
		char name[200], path[300];
		uint64_t size = 0, v[12];
		bool dir = false;

		strlcpy(name, (const char *)p[1], LESSER(sizeof(name), (size_t)s[1] + 1));
		sz[0] = 96;
		if (!frpc_map(NULL, name, path, sizeof(path)) || !frpc_stat_path(path, &size, &dir)) {
			*res = AEE_EFAILED;
			say("frpc: 22c3: stat(\"%s\"): NOT THERE\n", name);
		} else {
			uint8_t *b = (uint8_t *)po;

			bzero(v, sizeof(v));
			memcpy(b + 0, &v[0], 8);                        /* tsz */
			memcpy(b + 8, &v[0], 8);                        /* dev */
			v[1] = frpc_opens + 1;
			memcpy(b + 16, &v[1], 8);                       /* ino */
			po[6] = dir ? 040555u : 0100444u;               /* mode */
			po[7] = 1;                                      /* nlink */
			memcpy(b + 32, &v[0], 8);                       /* rdev */
			memcpy(b + 40, &size, 8);                       /* size; the times stay 0 */
			*res = 0;
			say("frpc: 22c3: stat(\"%s\") -> %s: %s, %llu bytes\n", name, path, dir ? "directory" : "file", size);
		}
	} else {
		say("frpc: 22c3: apps_std method %u: not served (AEE_EUNSUPPORTED)\n", method);
	}
	if (*res != 0) {
		/* (hexagonrpcd sends the out-buffers at their full asked sizes with a failed result too) */
		bzero(sz, sizeof(sz));
		sz[0] = method == 19 ? 4 : method == 4 ? 8 : method == 31 ? 96 : 0;
		if (method == 4 && got >= 1 && s[0] >= 8 && le32(p[0] + 4) <= sizeof(data)) {
			sz[1] = le32(p[0] + 4);
			bzero(data, sz[1]);
		}
	}
	return frpc_enc(enc, room, pp, sz, nout < 4 ? nout : 4);
}

static void
frpc_listener_probe(struct gchan *ch)
{
	uint32_t reqs = 16, rctx = 0, res = 0xffffffffu, served = 0, hdl = 0, ret_len = 0, serve = 0, secs = 20, idle_ms = 8000;
	uint64_t t0 = now_us();
	int32_t r;
	static uint8_t ret_enc[FRPC_READ_MAX + 256] __attribute__((section("__BOOTDATA,__icekeep")));   /* SIZE1 R6 */

	if (frpc_serve_forced) {
		serve = 1;              /* (the service: its root is set by iceadsp_frpc_serve) */
	}
	if (serve) {
		uint32_t idle_s = 5;

		reqs = reqs < 4000 ? 4000 : reqs;
		secs = 60;
		/* 22e: 22c3 / 22d's PD went quiet for 5 s after the two lists and was released at once (0 sensors): wait longer */
		idle_ms = idle_s * 1000;
		frpc_opens = frpc_open_fails = frpc_reads = frpc_bytes = 0;
		say("frpc: 22c3: serving the DSP's apps_std calls read-only from %s (%u requests / %u s at most)\n", frpc_root,
		    reqs, secs);
	}
	{
		static const char name[] = "adsp_default_listener";
		uint32_t pin[2] = { sizeof(name), 256 }, pout[2] = { 0, 0 };
		static char err[256];
		struct frpc_buf in[2] = { { pin, sizeof(pin) }, { (void *)(uintptr_t)name, sizeof(name) } },
		    out[2] = { { pout, sizeof(pout) }, { err, sizeof(err) } };

		r = frpc_invoke(ch, 1, 0, 0, in, 2, out, 2, 4, 3000, "remotectl_open(\"adsp_default_listener\")");
		say("frpc: 22c2: remotectl_open: retval %d, handle %#x, dlerr %#x, \"%.60s\"\n", r, pout[0], pout[1], err);
		if (r != 0 || pout[1] != 0) {
			return;
		}
		hdl = pout[0];
	}
	r = frpc_invoke(ch, 1, hdl, 0, NULL, 0, NULL, 0, 5, 3000, "adsp_default_listener_register");
	if (r != 0) {
		say("frpc: 22c2: register %s\n", r == INT32_MIN ? "unanswered" : "refused");
		return;
	}
	r = frpc_invoke(ch, 1, FRPC_HANDLE_LISTENER, 3, NULL, 0, NULL, 0, 2, 3000, "adsp_listener_init2");
	if (r != 0) {
		say("frpc: 22c2: init2 %s: no listener\n", r == INT32_MIN ? "unanswered" : "refused");
		return;
	}
	while (served < reqs && now_us() - t0 < (uint64_t)secs * 1000000ull && !g_broken && !adsp_stop_req) {
		uint32_t pin[4] = { rctx, res, ret_len, 1024 }, pout[4] = { 0 }, s[8] = { 0 }, nin, nout, method;
		static uint8_t inbufs[1024];
		const uint8_t *p[8] = { NULL };
		struct frpc_buf in[2] = { { pin, sizeof(pin) }, { ret_enc, ret_len } }, out[2] = { { pout, sizeof(pout) },
			                                                                       { inbufs, sizeof(inbufs) } };
		char text[160];
		unsigned t = 0, got;

		bzero(inbufs, sizeof(inbufs));
		if (serve) {
			g_quiet = true;
		}
		frpc_span = 10;         /* (slots 6-15: up to 32 KB of answer data) */
		r = frpc_invoke(ch, 1, FRPC_HANDLE_LISTENER, 4, in, 2, out, 2, 6, idle_ms, served ?
		    "adsp_listener_next2 (our answer, then the next request)" : "adsp_listener_next2 (the first request)");
		g_quiet = false;
		frpc_span = 1;
		if (r != 0) {
			say("frpc: 22c2: next2 %s after %u request(s); served: %u opens, %u not there, %u reads, %u bytes\n",
			    r == INT32_MIN ? "unanswered (no more requests for now)" : "refused", served, frpc_opens,
			    frpc_open_fails, frpc_reads, frpc_bytes);
			return;
		}
		method = (pout[2] >> 24) & 0x1f;
		nin = (pout[2] >> 16) & 0xff;
		nout = (pout[2] >> 8) & 0xff;
		got = frpc_dec(inbufs, LESSER(pout[3], (uint32_t)sizeof(inbufs)), nin, p, s);
		for (unsigned k = 0; k < got && t < sizeof(text) - 4; k++) {
			for (uint32_t i = 0; i < s[k] && t < sizeof(text) - 4; i++) {
				char c = (char)p[k][i];

				text[t++] = (c >= 32 && c < 127) ? c : '.';
			}
			text[t++] = '|';
		}
		text[t] = 0;
		if (!serve || pout[1] != 1 || (method != 4 && method != 9 && method != 3)) {
			say("frpc: 22c2: THE DSP ASKS: rctx %#x handle %u method %u (%u in, %u out), in-buffers \"%s\"\n", pout[0],
			    pout[1], method, nin, nout, text);
		}
		rctx = pout[0];
		res = 0xffffffffu;
		ret_len = 0;
		if (pout[1] == 0 && method == 0 && got >= 2) {           /* remotectl open(name) */
			static uint8_t errz[256];
			uint32_t po[2] = { 0, 0 }, sz[2] = { sizeof(po), 0 }, h = 0;
			const void *pp[2] = { po, errz };
			char nm[32];

			bzero(nm, sizeof(nm));
			memcpy(nm, p[1], LESSER(s[1], (uint32_t)sizeof(nm) - 1));
			h = strcmp(nm, "apps_std") == 0 ? 1 : strcmp(nm, "apps_mem") == 0 ? 2 : 0;
			po[0] = h;
			po[1] = h ? 0 : 0xffffffffu;
			if (s[0] >= 8) {
				sz[1] = LESSER(le32(p[0] + 4), (uint32_t)sizeof(errz));  /* the error text: as long as asked, empty */
			}
			ret_len = frpc_enc(ret_enc, sizeof(ret_enc), pp, sz, nout < 2 ? nout : 2);
			res = h ? 0 : 0xffffffffu;
			say("frpc: 22c2: our remotectl: open(\"%s\") -> %s\n", nm, h ? (h == 1 ? "handle 1 (apps_std)" :
			    "handle 2 (apps_mem)") : "not here (dlerr -1)");
		} else if (pout[1] == 0 && method == 1) {               /* remotectl close */
			uint32_t po[1] = { 0 }, sz[2] = { 4, 0 };
			const void *pp[2] = { po, NULL };

			ret_len = frpc_enc(ret_enc, sizeof(ret_enc), pp, sz, nout < 2 ? nout : 2);
			res = 0;
		} else if (serve && pout[1] == 1) {
			ret_len = frpc_apps_std(method, p, s, got, nout, &res, ret_enc, sizeof(ret_enc));
		} else {
			uint32_t sz[4] = { 0, 0, 0, 0 };
			const void *pp[4] = { NULL };

			ret_len = frpc_enc(ret_enc, sizeof(ret_enc), pp, sz, nout < 4 ? nout : 4);
			say("frpc: 22c2: %s method %u: answered FAILED (no file served yet)\n", pout[1] == 1 ? "apps_std" :
			    pout[1] == 2 ? "apps_mem" : "unknown handle", method);
		}
		served++;
	}
	say("frpc: 22c2: %u request(s); served: %u opens, %u not there, %u reads, %u bytes\n", served, frpc_opens,
	    frpc_open_fails, frpc_reads, frpc_bytes);
}

/* 22a (+ 22b attach, + 22c probe): set, use, put back */
static bool
frpc_level_22a(uint32_t level)
{
	uint32_t fsr;
	bool attached = false, leave = false;

	mark(M_SNS, MARK_BUSY);
	say("frpc: level 22%c (icefrpc=%u): apps-SMMU bank for FastRPC session %u (streams 0x1003/0x80, 0x1043/0x20)%s\n",
	    'a' + (int)level - 1, level, FRPC_SESSION, level >= 3 ? " + attach to the sensors PD + the listener probe" :
	    level == 2 ? " + attach to the sensors PD" : "; no DSP traffic");
	if (!fx_setup()) {
		say("frpc: 22a FAILED before any write or at the setup\n");
		mark(M_SNS, MARK_FAIL);
		return false;
	}
	if (level >= 2) {
		struct gchan *ch = frpc_channel();
		uint32_t client = 1;
		struct frpc_buf in = { &client, sizeof(client) };
		int32_t r;

		if (ch == NULL) {
			say("frpc: 22b REFUSED: \"fastrpcglink-apps-dsp\" is not open both ways\n");
		} else {
			r = frpc_invoke(ch, 0, FRPC_HANDLE_INIT, FRPC_RMID_ATTACH, &in, 1, NULL, 0, 0, 3000,
			    "fastrpc_init_attach(SENSORS_PD)");
			attached = r == 0;
			say("frpc: 22b ATTACH %s (retval %d)\n", attached ? "PASS: the sensors PD took us" : "FAILED", r);
			if (attached && level >= 3) {
				frpc_listener_probe(ch);
			} else if (level >= 3) {
				say("frpc: 22c REFUSED: no attach\n");
			}
			uint32_t keep = frpc_keep_forced ? 1u : 0u;

			if (attached && keep) {
				/* 22e: the sensors PD stays attached (the SNS steps that follow need its registry): no release */
				leave = true;
				say("frpc: icefrpc_keep=1: the sensors PD stays attached (no INIT_RELEASE), bank 8 stays set\n");
			} else if (attached && adsp_stop_req) {
				/* the run ends: no release; the DSP is shut down next and bank 8 put back after it (adsp_down) */
				leave = true;
				say("frpc: the run ends: no INIT_RELEASE; bank 8 goes back after the DSP's shutdown\n");
			} else if (attached) {
				leave |= frpc_outstanding;
				r = frpc_invoke(ch, 0, FRPC_HANDLE_INIT, FRPC_RMID_RELEASE, &in, 1, NULL, 0, 1, 3000,
				    "INIT_RELEASE (put back)");
				say("frpc: release: retval %d\n", r);
			}
			leave |= frpc_outstanding;
		}
	} else {
		for (int i = 0; i < 2000 && !g_broken; i++) {
			g_pump();
			sleep_ms(1);
		}
	}
	fsr = rd(fx.cb + 0x58);
	if (leave) {
		say("frpc: an invoke is still with the DSP: bank %u LEFT SET (FSR %#x), so its late answer lands in our buffer\n",
		    fx.bank, fsr);
	} else {
		fx_teardown();
	}
	say("frpc: 22%c done: FSR %#x, attach %s, bank %s\n", 'a' + (int)level - 1, fsr, level >= 2 ? (attached ? "ok" :
	    "FAILED") : "not asked", leave ? "LEFT SET" : "put back");
	mark(M_SNS, (level < 2 || attached) && fsr != 0 && fsr != 0x400 ? MARK_FAIL : (level < 2 || attached) ? MARK_OK :
	    MARK_FAIL);
	return level < 2 || attached;
}

/* level C2 on its own: set up, map at the DSP, check, unmap, put back */
static bool
audio_c2(struct gchan *apps)
{
	uint32_t handle;
	bool ok;

	say("c2: level C2 (icesmmu=1, the owner's decision): option A, SMR %s, our own bank\n", "9/10 or the first free pair (icesmmu_smr)");
	if (!c2_setup()) {
		say("c2: level C2 FAILED before any write or at the setup\n");
		return false;
	}
	handle = c2_dsp_map(apps);
	c2_fault_report("after the map");
	if (handle != 0) {
		c2_dsp_unmap(apps, handle);
	}
	c2_teardown();
	ok = handle != 0;
	say("c2: level C2 %s\n", ok ? "PASS: bank set, the DSP took the buffer's IOVA, unmapped, everything put back" :
	    "FAILED (the SMMU was put back)");
	return ok;
}

/*
 * ---- The microphone's bus (level E of the November test boots; the owner's yes for these LPASS clock writes, 31 Oct) -------
 * P123-96: up when macOS records (mic_bus_up, mic_path_up) and back down afterwards (mic_path_down), by the microphone's
 * thread: the clocks, the SoundWire master, the codec found on it; then the codec (17r1b), the stream and the decimator (17r1c)
 * and the DSP's graphs (17r2), below. The path (DT/UCM): WCD9395 AMIC1 -> ADC1 -> its SoundWire TX device -> swr2 (the TX
 * macro's master) -> TX macro DEC0. The second microphone (AMIC5) is not used.
 * Values (q90t tree): kaanapali.dtsi lpass_txmacro codec@6ae0000 ("qcom,sm8550-lpass-tx-macro": lpass_ver_11, flags
 * RESET_SWR only -- no NPL clock), clocks mclk = q6prmcc LPASS_CLK_ID_TX_CORE_MCLK, macro = LPASS_HW_MACRO_VOTE, dcodec
 * = LPASS_HW_DCODEC_VOTE, fsgen = lpass_vamacro (codec@7660000); swr2 soundwire@7630000 ("qcom,soundwire-v2.2.0",
 * swrm_v2_0_data: 50 rows, 16 columns), iface clock = the TX macro's swclk gate, pinctrl tx_swr_active (lpass_tlmm
 * pinctrl@7760000: gpio0 swr_tx_clk, gpio1/2/14 swr_tx_data, 2 mA, slew 1; clock bias off, data bus-hold); the board:
 * &swr2 wcd_tx codec@0,3 "sdw20217010e00" (SoundWire 2, manufacturer 0x0217, part 0x010e, unique id 3), wcd939x
 * reset-gpios tlmm 161 active low, supplies L15B / BOB1 / L1G.
 *   0. the codec powered and out of reset (mic_codec_power);
 *   1. PRM (q6prm.c): PRM_CMD_REQUEST_HW_RSC PARAM_ID_RSC_HW_CORE hw block 1 (LPASS_HW_MACRO_VOTE -> Q6PRM_HW_CORE_ID_LPASS)
 *      and 2 (DCODEC), then PARAM_ID_RSC_AUDIO_HW_CLK {TX_CORE_MCLK 0x30c, 19.2 MHz (tx_macro_probe clk_set_rate), attr
 *      COUPLE_NO 1, root 0} -- the order Linux's clocks reach the DSP (lpass_tlmm's probe holds macro + dcodec first);
 *      each answered with status 0 or nothing else is done (what was granted is released);
 *   2. the VA macro's fsgen (lpass-va-macro.c va_clk_rsc_fs_gen_request + fsgen_gate_enable);
 *   3. the TX macro: tx_macro_probe's SWR_CONTROL reset 1, clock 1, reset 0, then swclk_gate_enable (swr2's iface clock):
 *      FREQ_MCLK bit 0, MCLK_CONTROL bit 0, FS_CNT_CONTROL bit 0, SWR_CONTROL bit 0 -- each a read-modify-write, read back;
 *   4. swr2 only once MCLK_CONTROL and SWR_CONTROL read back enabled: ONE read of COMP_HW_VERSION (0x0); only if it is a
 *      v2.x version (0x02xxxxxx): the state read, the four LPASS TLMM pads to swr_tx (only if each
 *      is found as gpio or already swr_tx), qcom_swrm_init for v2 (FRAME_CTRL_BANK(0) rows 50 / cols 16 = 0xf, auto
 *      enumeration on, MCP_CFG no-pings 0x1f, LINK_MANAGER_EE CPU, V2 CLK_CTRL start, CMD_FIFO_CFG 7 | continue, COMP_CFG
 *      1 / 2, INTERRUPT_CLEAR all, COMP_CFG 3) -- except INTERRUPT_CPU_EN: left as found (no handler here: polled);
 *      the frame generator awaited (LINK_STATUS bit 0), then MCP_SLV_STATUS polled 500 ms; each attached
 *      device's ENUMERATOR_SLAVE_DEV_ID_1/2 read and decoded as sdw_extract_slave_id. Not done: the SCP writes the
 *      SoundWire core makes after an attach;
 *   5. everything put back in reverse (swr2, pads, TX macro, VA) with the found values, read back, then the MCLK, dcodec
 *      and macro released (or held: dsp_holdclk). No LPASS register is read after its clocks are given back.
 * Lines: "mic: ...". A recording makes about 270 of them, a register each: they need icequiet=0 (family 0x100). Always printed:
 * the first eight of a recording about something that is not as wanted (micok), and what mic_main says at its start and end.
 */
static unsigned mic_told;
#define micok(ok, ...) do { \
	if (!hakios_icequiet(0x100u) || (!(ok) && mic_told++ < 8)) { \
		kit_line("mic: ", __VA_ARGS__); \
	} \
} while (0)
#define mic(...) micok(true, __VA_ARGS__)
#define micsay(...) kit_line("mic: ", __VA_ARGS__)
#define MIC_TXM_PHYS            0x06ae0000UL
#define MIC_VA_PHYS             0x07660000UL
#define MIC_SWR_PHYS            0x07630000UL
#define MIC_LPI_PHYS            0x07760000UL
#define MIC_CTL_OE              (1u << 9)
#define MIC_CTL_EGPIO_PRESENT   (1u << 11)
#define MIC_CTL_EGPIO_ENABLE    (1u << 12)
#define MIC_TLMM161_PAGE        0x0f1a0000UL    /* tlmm 0x0f100000 + 0x1000 x 160 (16 KB aligned); gpio161 at +0x1000 */
#define MIC_CLK_TX_CORE_MCLK    0x30cu
#define MIC_MCLK_HZ             19200000u
#define MIC_HW_LPASS            1u
#define MIC_HW_DCODEC           2u
/* TX / VA macro (lpass-tx-macro.c, lpass-va-macro.c) */
#define TXM_MCLK_CONTROL        0x000u
#define TXM_FS_CNT_CONTROL      0x004u
#define TXM_SWR_CONTROL         0x008u
#define TXM_TOP_CFG0            0x080u
#define TXM_FREQ_MCLK           0x090u
/* swr2 (soundwire/qcom.c, v2 layout) */
#define SWR_HW_VERSION          0x0000u
#define SWR_COMP_CFG            0x0004u
#define SWR_LINK_MANAGER_EE     0x0018u
#define SWR_COMP_PARAMS         0x0100u
#define SWR_COMP_MASTER_ID      0x0104u
#define SWR_CMD_FIFO_CFG        0x0314u
#define SWR_ENUMERATOR_CFG      0x0500u
#define SWR_DEV_ID_1(m)         (0x0530u + 0x8u * (m))
#define SWR_DEV_ID_2(m)         (0x0534u + 0x8u * (m))
#define SWR_FRAME_CTRL_BANK0    0x101Cu
#define SWR_MCP_CFG             0x1048u
#define SWR_MCP_STATUS          0x104Cu
#define SWR_MCP_SLV_STATUS      0x1090u
#define SWR_INT_STATUS          0x5000u
#define SWR_INT_CPU_EN          0x5004u
#define SWR_INT_CLEAR           0x5008u
#define SWR_CMD_FIFO_STATUS     0x5050u
#define SWR_CLK_CTRL            0x5060u
#define SWR_LINK_STATUS         0x5064u
#define WCD_SDW_MFG             0x0217u
#define WCD_SDW_PART            0x010eu
#define WCD_SDW_TX_UNIQUE       3u

struct mic_blk {
	const char *name;
	uint64_t pa;
	vm_offset_t va;
};
static unsigned mic_writes, mic_bad;

/*
 * P123-96: the LPASS blocks are not touched any more once the DSP has crashed (its votes, and so their clocks, are gone then: an
 * access could hang the bus), nor once the loop has gone before a recording's thread was done: the DSP may be stopped next.
 */
static bool
mic_dead(void)
{
	return g_broken || mic_left || dsp_fatal();
}

static uint32_t
mrd(vm_offset_t a)
{
	return mic_dead() ? 0 : rd(a);
}

static void
mwr(vm_offset_t a, uint32_t v)
{
	if (!mic_dead()) {
		wr(a, v);
	}
}

static uint32_t
mic_rd(const struct mic_blk *b, uint32_t off)
{
	return mrd(b->va + off);
}

/* one write: the found value, the new one, the read-back (compared under `check`; 0 = write-only, nothing read) */
static bool
mic_wr(const struct mic_blk *b, uint32_t off, const char *reg, uint32_t val, uint32_t check)
{
	uint32_t was = check ? mrd(b->va + off) : 0, now = 0;
	bool ok;

	mwr(b->va + off, val);
	settle();
	if (check) {
		now = mrd(b->va + off);
	}
	ok = check == 0 || (now & check) == (val & check);
	mic_writes++;
	mic_bad += !ok;
	if (check) {
		micok(ok, "W %s %#llx %s: %#x -> %#x, read back %#x (%s)\n", b->name, b->pa + off, reg, was, val, now, ok ? "ok" :
		    "NOT AS WANTED");
	} else {
		mic("W %s %#llx %s: %#x (write-only)\n", b->name, b->pa + off, reg, val);
	}
	return ok;
}

/* regmap_update_bits: written only if the value changes */
static bool
mic_upd(const struct mic_blk *b, uint32_t off, const char *reg, uint32_t mask, uint32_t bits)
{
	uint32_t was = mrd(b->va + off), val = (was & ~mask) | (bits & mask);

	if (val == was) {
		mic("  %s %#llx %s: %#x already as wanted (mask %#x = %#x): not written\n", b->name, b->pa + off, reg, was, mask,
		    bits);
		return true;
	}
	return mic_wr(b, off, reg, val, mask);
}

/* one PRM request / release (q6prm.c's packets), from the microphone's thread; the DSP's status, or -1 */
static int32_t
mic_prm(bool request, uint32_t param_id, uint32_t id, uint32_t hz, const char *what)
{
	uint8_t b[64], *o = b;
	int32_t status;

	if (param_id == PARAM_ID_RSC_HW_CORE) {
		au_param(&o, GPR_PRM_IID, param_id, 4);
		au_put(&o, id);
	} else if (request) {
		au_param(&o, GPR_PRM_IID, param_id, 4 + 16);
		au_put(&o, 1);
		au_put(&o, id); au_put(&o, hz); au_put(&o, 1); au_put(&o, 0);
	} else {
		au_param(&o, GPR_PRM_IID, param_id, 4 + 4);
		au_put(&o, 1);
		au_put(&o, id);
	}
	status = gpr_call(NULL, GPR_PRM_IID, request ? PRM_REQUEST_HW_RSC : PRM_RELEASE_HW_RSC, b, (uint32_t)(o - b),
	    request ? PRM_RSP_REQUEST_HW_RSC : PRM_RSP_RELEASE_HW_RSC, what);
	micok(status == 0, "PRM %s param %#x, id %#x%s: %s: %s (status %#x)\n", request ? "REQUEST_HW_RSC" : "RELEASE_HW_RSC",
	    param_id, id, param_id == PARAM_ID_RSC_AUDIO_HW_CLK && request ? ", 19.2 MHz, COUPLE_NO, root 0" : "", what,
	    status == 0 ? "OK" : status == -1 ? "NO ANSWER" : "REFUSED", status);
	return status;
}

/*
 * Every mapping of level E is given back at its end, so it must be made unmappable: ml_io_map's mappings are permanent
 * VM map entries, and ml_io_unmap of one panics in vm_map_delete ("Attempting to remove permanent VM map entry",
 * ipad17h, 31 Oct, right after the gpio161 read). image_load's ml_io_map_unmappable / ml_io_unmap pair is the model.
 */
static vm_offset_t
mic_map(vm_offset_t pa, vm_size_t size)
{
	return ml_io_map_unmappable(pa, size, VM_WIMG_IO);
}

/*
 * The codec powered up as Linux's wcd939x_probe does on
 * this board (kaanapali-oneplus-iceland.dts wcd939x node: reset-gpios tlmm 161 ACTIVE_LOW, pinctrl wcd_default =
 * gpio161 function gpio, drive-strength 4, bias-disable; vdd-rxtx / vdd-io / vdd-buck = vreg_l15b_1p8, vdd-mic-bias =
 * vreg_bob1, vdd-px = vreg_l1g_1p2):
 *   a. pinctrl default: gpio161 CTL = function 0 (gpio), 4 mA, no pull, OE as found (0);
 *   b. devm_gpiod_get(OUT_LOW) of an active-low line = the pad driven HIGH (reset not asserted): IO out 1, then OE 1
 *      (msm_gpio_direction_output: the value, then OE);
 *   c. devm_regulator_bulk_get_enable: through our RPMh TCS (rpmh-regulator's commands, waited for), per regulator
 *      the mode it sets at registration (regulator-initial-mode), then the enable (with the fixed voltage first):
 *        L15B_E0 (pmh0101 ldo15, nldo530): MODE (+8) = 5 (AUTO -> NORMAL -> PMIC530 OPM), VOLTAGE (+0) = 1800 mV,
 *                                            ENABLE (+4) = 1;
 *        B1B_E0  (pmh0101 bob1):           MODE (+8) = 7 (HPM -> FAST -> PMIC5 BOB PWM), ENABLE (+4) = 1 (no voltage:
 *                                            min != max, Linux sends none);
 *        L1G_E0  (pmh0110 ldo1, nldo530):  MODE (+8) = 5, VOLTAGE (+0) = 1200 mV, ENABLE (+4) = 1;
 *      all three addresses must be in cmd-db or nothing at all is written;
 *   d. wcd939x_reset: the pad LOW (reset asserted) 30 us, HIGH again, 30 us.
 * The pad is put back as found at the recording's end (the codec held in reset again by its pull-down). The three RPMh votes
 * stay (not released): our TCS writes the apps DRV's vote, and a release could take away a vote the boot chain left
 * on the same DRV for the same rail (L15B is also the amplifiers' vddio) -- the same reason ACV is left alone.
 * Returns true when the pad was written (so it must be put back).
 */
static bool mic_rails;                  /* the three supplies are voted: once a boot, they stay */

static bool
mic_codec_power(vm_offset_t tlmm161, uint32_t *f_ctl, uint32_t *f_io)
{
	static const struct {
		const char *name;
		uint32_t mode, mv;              /* mv 0: no voltage command */
	} sup[3] = { { "L15B_E0", 5, 1800 }, { "B1B_E0", 7, 0 }, { "L1G_E0", 5, 1200 } };
	uint32_t addr[3], ctl, io;
	unsigned done = 0, asked = 0;
	vm_offset_t c = tlmm161 + 0x1000, o = tlmm161 + 0x1004;

	for (unsigned i = 0; i < 3; i++) {
		addr[i] = cmd_db_lookup(sup[i].name, NULL, NULL, 0);
		mic("power: cmd-db %s = %#x\n", sup[i].name, addr[i]);
		if (addr[i] == 0) {
			micok(false, "power: REFUSED: %s not in cmd-db: no pad write, no vote\n", sup[i].name);
			return false;
		}
	}
	*f_ctl = rd(c);
	*f_io = rd(o);
	/* a: pinctrl default */
	ctl = (*f_ctl & ~0x3ffu) | 0u /* no pull */ | 0u << 2 /* gpio */ | 1u << 6 /* 4 mA */ | (*f_ctl & MIC_CTL_OE);
	if (ctl & MIC_CTL_EGPIO_PRESENT) {
		ctl |= MIC_CTL_EGPIO_ENABLE;
	}
	mic("power: W tlmm gpio161 CTL %#x -> %#x (pinctrl wcd_default: gpio, 4 mA, bias-disable)\n", *f_ctl, ctl);
	wr(c, ctl);
	settle();
	/* b: gpiod_get OUT_LOW of an active-low line: the pad high */
	mic("power: W tlmm gpio161 IO %#x -> 0x2 (out 1: reset not asserted)\n", *f_io);
	wr(o, 2);
	settle();
	mic("power: W tlmm gpio161 CTL %#x -> %#x (OE 1)\n", ctl, ctl | MIC_CTL_OE);
	ctl |= MIC_CTL_OE;
	wr(c, ctl);
	settle();
	/* c: the supplies, through the exported vote (MODE, VOLTAGE, ENABLE each; logged as "RPMh vote: ...") */
	for (unsigned i = 0; i < 3 && !mic_rails; i++) {
		int r = hakios_iceland_rpmh_vote(sup[i].name, (int32_t)sup[i].mode, sup[i].mv * 1000u, true);

		asked++;
		done += r == 0;
		micok(r == 0, "power: RPMh %s mode %u, %u mV, enable 1: %s\n", sup[i].name, sup[i].mode, sup[i].mv, r == 0 ?
		    "done" : "NOT DONE");
	}
	if (done != asked) {
		micok(false, "power: %u of %u supply votes not done: NO RESET PULSE (the pad is put back at the end)\n", asked - done,
		    asked);
		return true;
	}
	mic_rails = true;
	/* d: wcd939x_reset (usleep_range(20, 30) after each edge) */
	mic("power: W tlmm gpio161 IO -> 0 (reset asserted), 30 us, IO -> 0x2 (released), 30 us\n");
	wr(o, 0);
	settle();
	delay_for_interval(30, NSEC_PER_USEC);
	wr(o, 2);
	settle();
	delay_for_interval(30, NSEC_PER_USEC);
	io = rd(o);
	mic("power: gpio161 now ctl %#x io %#x (in %u): the codec is %s\n", rd(c), io, io & 1, (io & 1) ?
	    "OUT OF RESET, SUPPLIES VOTED" : "STILL LOW (NOT out of reset)");
	return true;
}

/*
 * 17r1a (after the enumeration, before anything is written): the WCD9395's registers read through swr2's
 * command FIFO, as soundwire/qcom.c qcom_swrm_cmd_fifo_rd_cmd (v2 layout): CMD_FIFO_RD_CMD (+0x5024) = reg | id << 16 |
 * dev << 20 | len 1 << 24 (id 1..14, rising), then CMD_FIFO_STATUS (+0x5050) bits 20:16 > 0 awaited, CMD_FIFO_RD_FIFO
 * (+0x5040): data bits 7:0, its id bits 11:8 must match. The codec's registers sit below 0x8000 (wcd939x.h: 0x3000..)
 * so no SCP page write. Read: DIGITAL_CHIP_ID0..3 (0x3401..0x3404) and EAR_STATUS_REG_1 -- wcd939x_bind's version
 * check (CHIP_ID1, EAR_STATUS_REG_1). The only writes are the FIFO's own read commands (no codec register written).
 */
#define SWR_CMD_FIFO_RD_CMD     0x5024u
#define SWR_CMD_FIFO_RD_FIFO    0x5040u
static uint32_t mic_rcmd_id;

static int32_t
mic_cmd_read(const struct mic_blk *swr, unsigned dev, uint16_t reg)
{
	uint32_t val, st = 0, data = 0;

	mic_rcmd_id = mic_rcmd_id >= 14 ? 1 : mic_rcmd_id + 1;
	val = reg | mic_rcmd_id << 16 | (uint32_t)dev << 20 | 1u << 24;
	delay_for_interval(100, NSEC_PER_USEC);
	mwr(swr->va + SWR_CMD_FIFO_RD_CMD, val);
	delay_for_interval(250, NSEC_PER_USEC);
	for (int i = 0; i < 20; i++) {
		st = mrd(swr->va + SWR_CMD_FIFO_STATUS);
		if ((st >> 16) & 0x1f) {
			break;
		}
		delay_for_interval(500, NSEC_PER_USEC);
	}
	if (!((st >> 16) & 0x1f)) {
		micok(false, "r1a: read of %#x: nothing in the read FIFO (status %#x)\n", reg, st);
		return -1;
	}
	data = mrd(swr->va + SWR_CMD_FIFO_RD_FIFO);
	if (((data >> 8) & 0xf) != (mic_rcmd_id & 0xf)) {
		micok(false, "r1a: read of %#x: answer id %u, not ours %u (data %#x)\n", reg, (data >> 8) & 0xf, mic_rcmd_id, data);
		return -1;
	}
	return (int32_t)(data & 0xff);
}

static bool
mic_cmd_reads(const struct mic_blk *swr, unsigned dev)
{
	static const struct {
		uint16_t reg;
		const char *name;
	} r[] = { { 0x3401, "DIGITAL_CHIP_ID0" }, { 0x3402, "DIGITAL_CHIP_ID1" }, { 0x3403, "DIGITAL_CHIP_ID2" },
		  { 0x3404, "DIGITAL_CHIP_ID3" } };
	int32_t v[4];
	bool ok = true;

	for (unsigned i = 0; i < 4; i++) {
		v[i] = mic_cmd_read(swr, dev, r[i].reg);
		ok &= v[i] >= 0;
		mic("r1a: WCD9395 (device %u) %s %#x = %s%#x\n", dev, r[i].name, r[i].reg, v[i] < 0 ? "NO ANSWER " : "",
		    v[i] < 0 ? 0 : (uint32_t)v[i]);
	}
	mic("r1a %s: the codec's registers %s over swr2's command FIFO\n", ok ? "PASS" : "FAIL", ok ? "READ" :
	    "NOT ALL READ");
	return ok;
}

/*
 * 17r1b (after 17r1a's reads): the WCD9395 brought up for AMIC1 -> ADC1, as Linux:
 * wcd939x_io_init (bind), wcd939x_set_micbias_data (MICB1 2.7 V = VOUT 0x22, MICB2-4 1.8 V = 0x10: the DT), then the
 * DAPM order of AMIC1 -> ADC1: MIC BIAS1 (wcd939x_micbias_control MICB_ENABLE), ADC1 MUX = CH1_AMIC1, ADC1 PRE_PMU
 * (wcd939x_codec_enable_adc), ADC1 REQ PRE_PMU (wcd939x_adc_enable_req, mode NORMAL 3). Each write is a
 * read-modify-write over swr2's command FIFO (CMD_FIFO_WR_CMD +0x5020 = reg | id << 16 | dev << 20 | data << 24, as
 * qcom_swrm_cmd_fifo_wr_cmd), read back and compared under its mask. At the recording's end down in the reverse DAPM order
 * (ADC1 REQ / ADC1 POST_PMD, MICB1 off), and the codec goes back into reset with gpio161 (every register to its reset value).
 */
#define SWR_CMD_FIFO_WR_CMD     0x5020u
static uint32_t mic_wcmd_id;
static unsigned mic_cdc_writes, mic_cdc_bad;
static const char *mic_tag = "r1b";     /* the line prefix of the codec writes: r1b, r1c */

static bool
mic_cmd_write(const struct mic_blk *swr, unsigned dev, uint16_t reg, uint8_t val)
{
	mic_wcmd_id = mic_wcmd_id >= 14 ? 1 : mic_wcmd_id + 1;
	mwr(swr->va + SWR_CMD_FIFO_WR_CMD, reg | mic_wcmd_id << 16 | (uint32_t)dev << 20 | (uint32_t)val << 24);
	delay_for_interval(100, NSEC_PER_USEC);
	return true;
}

/* snd_soc_component_write_field: the field `mask` set to `field` (shifted into the mask), read back */
static bool
mic_cdc_field(const struct mic_blk *swr, unsigned dev, uint16_t reg, const char *name, uint8_t mask, uint8_t field)
{
	int32_t was = mic_cmd_read(swr, dev, reg), now;
	unsigned shift = (unsigned)__builtin_ctz(mask);
	uint8_t val;
	bool ok;

	if (was < 0) {
		micok(false, "%s: W %s %#x: NOT READ: not written\n", mic_tag, name, reg);
		mic_cdc_bad++;
		return false;
	}
	val = (uint8_t)((was & ~mask) | ((field << shift) & mask));
	if (val != (uint8_t)was) {
		(void)mic_cmd_write(swr, dev, reg, val);
		mic_cdc_writes++;
	}
	now = mic_cmd_read(swr, dev, reg);
	ok = now >= 0 && ((uint32_t)now & mask) == (val & mask);
	mic_cdc_bad += !ok;
	micok(ok, "%s: W %s %#x [mask %#x] = %u: %#x -> %#x, read back %#x (%s)\n", mic_tag, name, reg, mask, field, was, val,
	    now < 0 ? 0 : (uint32_t)now, ok ? "ok" : now < 0 ? "NOT READ" : "NOT AS WANTED");
	return ok;
}

struct mic_cdc_step {
	uint16_t reg;
	const char *name;
	uint8_t mask, field;
};
static const struct mic_cdc_step mic_cdc_up_list[] = {
		/* wcd939x_io_init */
		{ 0x3001, "ANA_BIAS ANALOG_BIAS_EN", 0x80, 1 }, { 0x3001, "ANA_BIAS PRECHRG_EN", 0x40, 1 },
		{ 0, "(10 ms)", 0, 0 },
		{ 0x3001, "ANA_BIAS PRECHRG_EN off", 0x40, 0 },
		/*
		 * w4-audio round 6: the one write of wcd939x_io_init that was missing here (found by comparing the two write
		 * lists, 16 Nov): on version 1.1 and later (wcd939x_read_version: DIGITAL_CHIP_ID1 0x3402 not 0 is 2.0; this
		 * tablet reads 1) the bandgap's fine adjustment, BIAS_VBG_FINE_ADJ 0x3029 = 0xa5 -- the reference of the
		 * analog biases, the microphone's among them. Tablet runs had a raw floor near -56 dBFS RMS where Fedora's UCM
		 * notes -64 .. -70 at the same gains; whether this trim is the difference is not known. Not fatal if it does
		 * not read back, skipped on version 1.0 (mic_cdc_up).
		 */
		{ 0x3029, "BIAS_VBG_FINE_ADJ 0xa5 (wcd939x_io_init, version >= 1.1)", 0xff, 0xa5 },
		{ 0x3140, "HPH RDAC_HD2_CTL_L RES_DIV", 0x3f, 0x15 }, { 0x3141, "HPH RDAC_HD2_CTL_R RES_DIV", 0x3f, 0x15 },
		{ 0x345b, "CDC_DMIC_CTL CLK_SCALE_EN", 0x02, 1 },
		{ 0x31e1, "FE_ICTRL_STG2CASC_ULP SCBIAS_ULP0P6M", 0xf0, 1 }, { 0x31e1, "FE_ICTRL_STG2CASC_ULP VALUE", 0x0f, 4 },
		{ 0x31df, "FE_ICTRL_STG2MAIN_ULP VALUE", 0x1f, 8 },
		{ 0x306b, "MICB1_TEST_CTL_1 NOISE_FILT_RES", 0xe0, 7 }, { 0x306e, "MICB2_TEST_CTL_1 NOISE_FILT_RES", 0xe0, 7 },
		{ 0x3071, "MICB3_TEST_CTL_1 NOISE_FILT_RES", 0xe0, 7 }, { 0x3074, "MICB4_TEST_CTL_1 NOISE_FILT_RES", 0xe0, 7 },
		{ 0x308f, "TX_3_4_TEST_BLK_EN2 TXFE2_MBHC_CLKRST_EN", 0x01, 0 },
		{ 0x30e2, "HPH_SURGE_EN HPHL", 0x80, 0 }, { 0x30e2, "HPH_SURGE_EN HPHR", 0x40, 0 },
		{ 0x30ce, "HPH_OCP_CTL OCP_FSM_EN", 0x10, 1 }, { 0x30ce, "HPH_OCP_CTL SCD_OP_EN", 0x02, 1 },
		{ 0x3581, "E_CFG0 (IDLE_STEREO | AUTO_DISABLE_ANC)", 0xff, 0x05 },
		/* wcd939x_set_micbias_data (DT: micbias1 2.7 V, 2-4 1.8 V) */
		{ 0x3022, "ANA_MICB1 VOUT 2.7 V", 0x3f, 0x22 }, { 0x3023, "ANA_MICB2 VOUT 1.8 V", 0x3f, 0x10 },
		{ 0x3025, "ANA_MICB3 VOUT 1.8 V", 0x3f, 0x10 }, { 0x3026, "ANA_MICB4 VOUT 1.8 V", 0x3f, 0x10 },
		/* MIC BIAS1 PRE_PMU: wcd939x_micbias_control(MIC_BIAS_1, MICB_ENABLE) */
		{ 0x3409, "CDC_DIG_CLK_CTL TXD3_CLK_EN", 0x80, 1 }, { 0x3409, "CDC_DIG_CLK_CTL TXD2_CLK_EN", 0x40, 1 },
		{ 0x3409, "CDC_DIG_CLK_CTL TXD1_CLK_EN", 0x20, 1 }, { 0x3409, "CDC_DIG_CLK_CTL TXD0_CLK_EN", 0x10, 1 },
		{ 0x3408, "CDC_ANA_CLK_CTL ANA_TX_DIV2_CLK_EN", 0x10, 1 },
		{ 0x3417, "CDC_ANA_TX_CLK_CTL ANA_TXSCBIAS_CLK_EN", 0x01, 1 },
		{ 0x306c, "MICB1_TEST_CTL_2 IBIAS_LDO_DRIVER", 0x07, 1 }, { 0x306f, "MICB2_TEST_CTL_2 IBIAS_LDO_DRIVER", 0x07, 1 },
		{ 0x3072, "MICB3_TEST_CTL_2 IBIAS_LDO_DRIVER", 0x07, 1 }, { 0x3075, "MICB4_TEST_CTL_2 IBIAS_LDO_DRIVER", 0x07, 1 },
		{ 0x3022, "ANA_MICB1 ENABLE (MICBIAS1 ON)", 0xc0, 1 },
		{ 0, "(1 ms)", 0, 0 },
		/* ADC1 MUX = CH1_AMIC1; ADC1 PRE_PMU; ADC1 REQ PRE_PMU */
		{ 0x3127, "TX_NEW_CH12_MUX ADC1 = CH1_AMIC1", 0x07, 1 },
		{ 0x3408, "CDC_ANA_CLK_CTL ANA_TX_CLK_EN", 0x08, 1 }, { 0x3408, "CDC_ANA_CLK_CTL ANA_TX_DIV2_CLK_EN", 0x10, 1 },
		{ 0x3457, "CDC_REQ_CTL FS_RATE_4P8", 0x02, 1 }, { 0x3457, "CDC_REQ_CTL NO_NOTCH", 0x01, 0 },
		{ 0x300f, "ANA_TX_CH2 HPF1_INIT", 0x40, 1 },
		{ 0x3410, "CDC_TX_ANA_MODE_0_1 TXD0_MODE NORMAL", 0x0f, 3 },
		{ 0x3409, "CDC_DIG_CLK_CTL TXD0_CLK_EN", 0x10, 1 },
		{ 0x300f, "ANA_TX_CH2 HPF1_INIT off", 0x40, 0 },
}, mic_cdc_down_list[] = {
		/* ADC1 REQ POST_PMD, ADC1 POST_PMD, MIC BIAS1 POST_PMD (MICB_DISABLE) */
		{ 0x3410, "CDC_TX_ANA_MODE_0_1 TXD0_MODE 0", 0x0f, 0 }, { 0x3409, "CDC_DIG_CLK_CTL TXD0_CLK_EN off", 0x10, 0 },
		{ 0x3408, "CDC_ANA_CLK_CTL ANA_TX_DIV2_CLK_EN off", 0x10, 0 },
		{ 0x3408, "CDC_ANA_CLK_CTL ANA_TX_CLK_EN off", 0x08, 0 },
		{ 0x3127, "TX_NEW_CH12_MUX ADC1 = AMIC_DISABLE", 0x07, 0 },
		{ 0x3022, "ANA_MICB1 ENABLE off (MICBIAS1 OFF)", 0xc0, 0 },
};

/* 17r1b's up list (stops at the first step not read back as wanted) */
static bool
mic_cdc_up(const struct mic_blk *swr, unsigned dev)
{
	const struct mic_cdc_step *up = mic_cdc_up_list;
	static bool no_trim;                            /* P123-96: it did not read back once: not tried at every recording */
	bool ok = true;

	for (size_t i = 0; i < sizeof(mic_cdc_up_list) / sizeof(mic_cdc_up_list[0]) && ok; i++) {
		if (up[i].mask == 0) {
			delay_for_interval(up[i].name[1] == '1' && up[i].name[2] == '0' ? 10 : 1, NSEC_PER_MSEC);
			continue;
		}
		if (up[i].reg == 0x3029 && no_trim) {
			continue;
		}
		if (up[i].reg == 0x3029) {              /* round 6: the bandgap trim (see the list) */
			int32_t id1 = mic_cmd_read(swr, dev, 0x3402), was = mic_cmd_read(swr, dev, 0x3029);
			unsigned bad = mic_cdc_bad;

			if (id1 <= 0) {
				mic("%s: BIAS_VBG_FINE_ADJ 0x3029 found %#x: NOT written (%s)\n", mic_tag, was < 0 ? 0 : (uint32_t)was,
				    "DIGITAL_CHIP_ID1 0 or not read: version 1.0 or unknown");
				continue;
			}
			if (!mic_cdc_field(swr, dev, up[i].reg, up[i].name, up[i].mask, up[i].field)) {
				mic_cdc_bad = bad;              /* (not one of the path's own writes: the bring-up goes on) */
				no_trim = true;
				mic("%s: BIAS_VBG_FINE_ADJ did not read back as written: left, the bring-up goes on\n", mic_tag);
			}
			continue;
		}
		ok &= mic_cdc_field(swr, dev, up[i].reg, up[i].name, up[i].mask, up[i].field);
	}
	return ok;
}

/* 17r1b's down list (every step, whatever the earlier ones gave) */
static void
mic_cdc_down(const struct mic_blk *swr, unsigned dev)
{
	const struct mic_cdc_step *down = mic_cdc_down_list;

	for (size_t i = 0; i < sizeof(mic_cdc_down_list) / sizeof(mic_cdc_down_list[0]); i++) {
		(void)mic_cdc_field(swr, dev, down[i].reg, down[i].name, down[i].mask, down[i].field);
	}
}

/*
 * ---- 17r1c (after 17r1b's up list; ADC1 / MICBIAS1 stay up) ------------------------------------------------------------
 * The SoundWire capture stream of ADC1 on both ends and the TX macro's decimator 0, as Linux does it on this board (UCM
 * OnePlus-Pad4 HiFi.conf "Mic": ADC1 MUX CH1_AMIC1, ADC1 Switch 1, ADC1 Volume 14, TX DEC0 MUX SWR_MIC, TX SMIC MUX0
 * SWR_MIC0, TX_AIF1_CAP Mixer DEC0, TX_DEC0 Volume 84 = 0 dB; DT kaanapali-oneplus-iceland.dts wcd-capture-dai-link =
 * q6apmbedai TX_CODEC_DMA_TX_3 <-> wcd939x 1 + swr2 + lpass_txmacro 0; &swr2 wcd_tx qcom,tx-port-mapping <2 2 3 4>: the
 * WCD's TX port 1 (ADC1-4) is swr2's port 2; kaanapali.dtsi swr2: din-ports 4, dout-ports 0, for port 2 sinterval-low
 * 0x01, offset1 0, offset2 0, hstart / hstop / word-length / block-pack-mode / block-group-count 0xff (not given),
 * lane-control 0x02). Only ADC1 / DEC0 (AMIC1, the bottom mic), one channel; the second mic (ADC2 / DEC1) is not used.
 *   a. codec, wcd939x.c: "ADC1 Volume" 14 = ANA_TX_CH1 0x300e [4:0] (SOC_SINGLE_TLV max 20); "ADC1 Switch" =
 *      wcd939x_set_swr_port: the slave's port 1, channel mask 0x1 (no register: wcd939x_sdw_hw_params ->
 *      sdw_stream_add_slave); ADC1_MIXER PRE_PMU = wcd939x_tx_swr_ctrl -> wcd939x_set_swr_clk_rate(9.6 MHz, ADC mode
 *      NORMAL) for the current and the other bank = DIGITAL_SWR_TX_CLK_RATE 0x3405 [3:0] = 0, [7:4] = 0 (POST_PMD: the same);
 *   b. the TX macro's mux kcontrols (lpass-tx-macro.c, LPASS above v9.0.0 = the v9_2 widgets): "TX DEC0 MUX" SWR_MIC =
 *      ADC_MUX0_CFG1 0x104 [1:0] = 1; "TX SMIC MUX0" SWR_MIC0 = tx_macro_put_dec_enum -> tx_macro_update_smic_sel_v9_2
 *      (widget shift 0): TX0_TX_PATH_CFG0 0x404 ADC_DMIC_SEL [7] = 0, then ADC_MUX0_CFG0 0x100 [3:0] = 1; "TX_DEC0
 *      Volume" 84 = TX0_TX_VOL_CTL 0x40c = 0x00 (s8 dB: 84 - 84); tx_macro_hw_params: TX0_TX_PATH_CTL 0x400 PCM_RATE
 *      [3:0] = 4 (48 kHz);
 *   c. the stream, soundwire/stream.c with qcom.c's own compute_params (qcom_snd_sdw_prepare = sdw_prepare_stream +
 *      sdw_enable_stream); the bus starts in the bank MCP_STATUS shows (qcom_swrm_probe: params->curr_bank);
 *      sdw_program_params into the next bank b: slave DP1 (sdw_program_slave_port_params; wcd939x_tx_dpn_prop: type
 *      SIMPLE, simple_ch_prep_sm; prop.lane_control_support): PortCtrl 0x102 [3:0] = 0 (sdw_update_no_pm), BlockCtrl1
 *      0x103 = bps - 1: Linux's never-filled port_params give 0xff, which the WCD does not take (reads 0, 17r1c);
 *      since 17r1d the stream's bps 1 (wcd939x_sdw_hw_params) -> 0, the value the device holds either way, SampleCtrl1_Bb 0x122/0x132 = sample_interval - 1 = si = 1, OffsetCtrl1_Bb 0x124/0x134 = 0,
 *      LaneCtrl_Bb 0x128/0x138 = 2 (no BlockCtrl2: blk_grp_ctrl_valid is never set; a SIMPLE port gets no OffsetCtrl2 /
 *      BlockCtrl3 / SampleCtrl2 / HCtrl); master port 2, qcom_swrm_transport_params: DP_PORT_CTRL_BANK(2, b)
 *      0x1224/0x1264 = off1 << 8 | off2 << 16 | si = 0x1, DP_PORT_CTRL_2_BANK 0x1228/0x1268 = lane 2, DP_PORT_HCTRL_BANK
 *      0x1234/0x1274 = 0xf0 (no hstart / hstop: SWR_HSTOP_MAX_VAL << 4 | SWR_HSTART_MIN_VAL), then qcom_swrm_port_params:
 *      SWRM_DPn_BLOCK_CTRL_1(0x112c, p_params->num) = p_params->bps - 1 with the never-filled port_params (num 0, bps
 *      0): 0x102c <- 0xffffffff -- Linux's write exactly as it happens on this board;
 *      sdw_notify_config -> wcd_bus_config: slave SCP_HOST_CLK_DIV2_CTL_Bb 0xe0/0xf0 = 0x01;
 *      do_bank_switch: qcom_swrm_pre_bank_switch: MCP_FRAME_CTRL_BANK(b) 0x101c/0x105c [7:0] = rows 50 / cols 16
 *      (0x0f); sdw_bank_switch: SCP_FrameCtrl_Bb 0x60/0x70 = 0x0f BROADCAST (device 15, command id 15,
 *      qcom_swrm_cmd_fifo_wr_cmd), swrm_wait_for_wr_fifo_done, the broadcast's end (SWRM_INTERRUPT_STATUS_
 *      SPECIAL_CMD_ID_FINISHED; polled, cleared if seen) and MCP_STATUS's bank awaited (TIMEOUT_MS 100);
 *      prepare = program(b) + switch (no PrepareCtrl: simple_ch_prep_sm; wcd939x has no port_prep op); enable =
 *      program(b) + sdw_enable_disable_ports(b): slave ChannelEn_Bb 0x120/0x130 = 0x1, master DP_PORT_CTRL_BANK(2, b) |=
 *      0x1 << 24 (qcom_swrm_port_enable), switch;
 *   d. the decimator (DAPM, the mux group powers before the codec's mixers): tx_macro_enable_dec PRE_PMU: CFG0 ADC_MODE
 *      [2:1] = dec_mode 0, TX_PATH_CTL PGA_MUTE [4] = 1; POST_PMU: TX0 ADPT_CTRL 0x800 = 0 only for LPASS codec >= 2.8
 *      (the VA macro's CORE_ID_0..2 read as va_macro_set_lpass_codec_version; VA mapped), CLK_EN [5] = 1, (AMIC:
 *      no SEC2 gate clear), CFG0 HPF_CUT [6:5] = 2 (150 Hz) unless already, SEC2 0x418 [1:0] = 2 then 1, 6 ms, TX_VOL_CTL
 *      rewritten (gain after enable); then a's tx_swr_ctrl; tx_macro_digital_mute(0): PGA_MUTE 0;
 *      tx_macro_tx_hpf_corner_freq_callback at 300 ms: HPF_CUT back as found, SEC2 [1:0] = 2 then 1;
 *   e. 17r2's graphs run, the recording lasts; with icequiet=0 the state is read once while it runs (mic_r1c_status: swr2
 *      LINK_STATUS / MCP_STATUS / INT_STATUS / CMD_FIFO_STATUS, port 2's bank registers, the slave's DP1, the decimator);
 *   f. down: tx_macro_digital_mute(1); sdw_disable_stream (ports off in the next bank, program, switch, ports off in the
 *      other bank) + sdw_deprepare_stream (program, switch) -- 4 bank switches in all, the bus ends in the bank it
 *      started in; tx_swr_ctrl POST_PMD; tx_macro_enable_dec PRE_PMD / POST_PMD (CLK_EN 0, ADC_MODE 0, PGA_MUTE 0); then
 *      every register written here back as found (TX macro mux / path / volume / SEC2 / ADPT, ANA_TX_CH1, swr2's port 2
 *      bank registers, 0x102c, MCP_FRAME_CTRL_BANK of the other bank); then 17r1b's down list and gpio161 as before.
 * Not done (Linux does it, the stream does not need it): sdw_initialize_slave's SCP / DPn interrupt masks and the
 * interrupt handling (INTERRUPT_CPU_EN stays as found; status polled). Lines "mic: r1c: ...", result "mic: r1c PASS/FAIL".
 */
#define SWR_DP_PORT_CTRL(n, b)          (0x1124u + 0x100u * ((n) - 1u) + 0x40u * (b))
#define SWR_DP_PORT_CTRL_2(n, b)        (0x1128u + 0x100u * ((n) - 1u) + 0x40u * (b))
#define SWR_DP_HCTRL(n, b)              (0x1134u + 0x100u * ((n) - 1u) + 0x40u * (b))
#define SWR_DP_BLOCK_CTRL_1_NUM0        0x102cu         /* SWRM_DPn_BLOCK_CTRL_1(0x112c, 0) */
#define SWR_FRAME_CTRL_BANK(b)          (0x101Cu + 0x40u * (b))
#define SWR_INT_SPECIAL_CMD_DONE        (1u << 10)
#define MIC_M_PORT                      2u              /* swr2's port for the WCD's TX port 1 */
#define MIC_S_PORT                      1u              /* WCD939X_ADC_1_4_PORT */
#define MIC_CH_MASK                     0x1u            /* WCD939X_ADC1: BIT(0) */
#define MIC_SI                          1u              /* qcom,ports-sinterval-low of port 2 */
#define MIC_LANE                        2u              /* qcom,ports-lane-control of port 2 */
#define MIC_FRAMECTRL                   0x0fu           /* col index 7 (16) | row index 1 (50) << 3 */
#define SDW_DP1(r)                      (0x100u * MIC_S_PORT + (r))
#define SDW_SCP_FRAMECTRL(b)            (0x60u + 0x10u * (b))
#define SDW_SCP_HOST_CLK_DIV2(b)        (0xe0u + 0x10u * (b))
#define TXM_ADC_MUX0_CFG0               0x100u
#define TXM_ADC_MUX0_CFG1               0x104u
#define TXM_TX0_PATH_CTL                0x400u
#define TXM_TX0_PATH_CFG0               0x404u
#define TXM_TX0_VOL_CTL                 0x40cu
#define TXM_TX0_PATH_SEC2               0x418u
#define TXM_TX0_ADPT_CTRL               0x800u

/* sdw_write_no_pm over swr2's FIFO (always written, as the SoundWire core does), read back under `check` */
static bool
mic_sdw_w(const struct mic_blk *swr, unsigned dev, uint16_t reg, const char *name, uint8_t val, uint8_t check)
{
	int32_t was = mic_cmd_read(swr, dev, reg), now;
	bool ok;

	(void)mic_cmd_write(swr, dev, reg, val);
	mic_cdc_writes++;
	now = mic_cmd_read(swr, dev, reg);
	ok = now >= 0 && ((uint32_t)now & check) == ((uint32_t)val & check);
	mic_cdc_bad += !ok;
	micok(ok, "%s: W slave %s %#x = %#x: found %#x%s, read back %#x [mask %#x] (%s)\n", mic_tag, name, reg, val,
	    was < 0 ? 0 : (uint32_t)was, was < 0 ? " (NOT READ)" : "", now < 0 ? 0 : (uint32_t)now, check, ok ? "ok" :
	    now < 0 ? "NOT READ" : "NOT AS WANTED");
	return ok;
}

static struct {
	uint32_t curr, start;           /* the bus's bank now / at the start */
	uint32_t f_pc[2], f_pc2[2], f_hc[2], f_bc1, f_frame[2];
	bool prepared, enabled;
	unsigned switches, switch_bad;
} mr;

/* do_bank_switch for our one master: qcom_swrm_pre_bank_switch + sdw_bank_switch (the broadcast) */
static bool
mic_bank_switch(const struct mic_blk *swr, unsigned dev, const char *why)
{
	uint32_t next = mr.curr ^ 1u, st = 0, bank = mr.curr, v, st0 = mic_rd(swr, SWR_INT_STATUS);
	uint64_t t0;
	char n[64];
	bool ok;

	v = mic_rd(swr, SWR_FRAME_CTRL_BANK(next));
	snprintf(n, sizeof(n), "MCP_FRAME_CTRL_BANK(%u) rows 50 / cols 16", next);
	(void)mic_wr(swr, SWR_FRAME_CTRL_BANK(next), n, (v & ~0xffu) | MIC_FRAMECTRL, 0xff);
	mic("%s: bank switch (%s): W BROADCAST SCP_FrameCtrl_B%u %#x = %#x (device 15, command id 15) via CMD_FIFO_WR_CMD\n",
	    mic_tag, why, next, SDW_SCP_FRAMECTRL(next), MIC_FRAMECTRL);
	mwr(swr->va + SWR_CMD_FIFO_WR_CMD, SDW_SCP_FRAMECTRL(next) | 0xfu << 16 | 15u << 20 | (uint32_t)MIC_FRAMECTRL << 24);
	mic_cdc_writes++;
	for (int i = 0; i < 30 && ((mic_rd(swr, SWR_CMD_FIFO_STATUS) >> 8) & 0x1f); i++) {     /* swrm_wait_for_wr_fifo_done */
		delay_for_interval(500, NSEC_PER_USEC);
	}
	t0 = now_us();
	while (now_us() - t0 < 100000ull) {                     /* the broadcast completion, TIMEOUT_MS 100 */
		st = mic_rd(swr, SWR_INT_STATUS);
		bank = mic_rd(swr, SWR_MCP_STATUS) & 1;
		if ((st & SWR_INT_SPECIAL_CMD_DONE) || bank == next) {
			break;
		}
		delay_for_interval(200, NSEC_PER_USEC);
	}
	delay_for_interval(200, NSEC_PER_USEC);
	st = mic_rd(swr, SWR_INT_STATUS);
	bank = mic_rd(swr, SWR_MCP_STATUS) & 1;
	if (st & SWR_INT_SPECIAL_CMD_DONE) {
		(void)mic_wr(swr, SWR_INT_CLEAR, "INTERRUPT_CLEAR SPECIAL_CMD_ID_FINISHED", SWR_INT_SPECIAL_CMD_DONE, 0);
	}
	/*
	 * 17r2c: no read-back of the slave's SCP_FrameCtrl any more (Linux never reads it): on this WCD that read is not
	 * acknowledged -- it returned 0 and latched INT_STATUS bit 19 (CMD_IGNORED_AND_EXEC_CONTINUED, CMD_FIFO_CFG's
	 * continue-on-ignore), seen from the second switch on in 17r1c / 17r1d / 17r2b. INT_STATUS is logged before the
	 * broadcast and after it, so a new ignored command shows where it came from.
	 */
	(void)dev;
	ok = bank == next;
	mr.switches++;
	mr.switch_bad += !ok;
	micok(ok, "%s: bank switch (%s) %s after %llu us: MCP_STATUS bank %u (wanted %u), INT_STATUS before %#x after %#x "
	    "(special command %s%s)\n", mic_tag, why, ok ? "DONE" : "NOT DONE", now_us() - t0, bank, next, st0, st,
	    (st & SWR_INT_SPECIAL_CMD_DONE) ? "finished" : "bit not seen", ((st & ~st0) & (1u << 19)) ?
	    "; NEW bit 19: a command since the last read was IGNORED" : "");
	mr.curr = bank;                 /* (Linux flips its record; here the bank the hardware shows) */
	return ok;
}

/* sdw_program_params for our stream into bank b: the slave's DP1, swr2's port 2, then wcd_bus_config */
static bool
mic_sdw_program(const struct mic_blk *swr, unsigned dev, uint32_t b)
{
	char n[96];
	bool ok = true;

	ok &= mic_cdc_field(swr, dev, SDW_DP1(0x02), "slave DP1 PortCtrl data / flow mode 0", 0x0f, 0);
	/*
	 * BlockCtrl1 = bps - 1. On this tree p_rt->port_params is never filled (qcom_swrm_compute_params only with
	 * ports-word-length), so Linux sends (u8)(0 - 1) = 0xff -- 17r1c (31 Oct) wrote that and the WCD read back 0 (the
	 * 6-bit word length rejected / ignored it). 17r1d writes the stream's word length instead: wcd939x_sdw_hw_params
	 * sconfig.bps = 1 (PDM, 1 bit per sample) -> 1 - 1 = 0, which is also what the device holds after Linux's write.
	 * (Not 0x0f: the SoundWire stream's bps here is the codec's 1, not the PCM sample width.)
	 */
	ok &= mic_sdw_w(swr, dev, SDW_DP1(0x03), "DP1 BlockCtrl1 = stream bps 1 - 1 (wcd939x_sdw_hw_params)", 0x00, 0x3f);
	snprintf(n, sizeof(n), "DP1 SampleCtrl1_B%u = sample_interval - 1", b);
	ok &= mic_sdw_w(swr, dev, SDW_DP1(b ? 0x32 : 0x22), n, MIC_SI, 0xff);
	snprintf(n, sizeof(n), "DP1 OffsetCtrl1_B%u = offset1", b);
	ok &= mic_sdw_w(swr, dev, SDW_DP1(b ? 0x34 : 0x24), n, 0, 0xff);
	snprintf(n, sizeof(n), "DP1 LaneCtrl_B%u = lane", b);
	ok &= mic_sdw_w(swr, dev, SDW_DP1(b ? 0x38 : 0x28), n, MIC_LANE, 0x07);
	snprintf(n, sizeof(n), "DP2 PORT_CTRL_BANK(%u) = si 1, offset1 0, offset2 0", b);
	ok &= mic_wr(swr, SWR_DP_PORT_CTRL(MIC_M_PORT, b), n, MIC_SI, 0xffffffffu);
	snprintf(n, sizeof(n), "DP2 PORT_CTRL_2_BANK(%u) = lane 2", b);
	ok &= mic_wr(swr, SWR_DP_PORT_CTRL_2(MIC_M_PORT, b), n, MIC_LANE, 0xff);
	snprintf(n, sizeof(n), "DP2 PORT_HCTRL_BANK(%u) = hstop 0xf, hstart 0", b);
	ok &= mic_wr(swr, SWR_DP_HCTRL(MIC_M_PORT, b), n, 0xf0, 0xff);
	(void)mic_wr(swr, SWR_DP_BLOCK_CTRL_1_NUM0, "BLOCK_CTRL_1 of port num 0 = bps - 1 (qcom_swrm_port_params, Linux as is)",
	    0xffffffffu, 0);
	snprintf(n, sizeof(n), "SCP_HOST_CLK_DIV2_CTL_B%u = 1 (wcd_bus_config)", b);
	ok &= mic_sdw_w(swr, dev, SDW_SCP_HOST_CLK_DIV2(b), n, 0x01, 0xff);
	return ok;
}

/* sdw_enable_disable_ports into bank b: the slave's ChannelEn, then qcom_swrm_port_enable */
static bool
mic_sdw_ports(const struct mic_blk *swr, unsigned dev, uint32_t b, bool en)
{
	uint32_t v = mic_rd(swr, SWR_DP_PORT_CTRL(MIC_M_PORT, b));
	char n[80];
	bool ok;

	snprintf(n, sizeof(n), "DP1 ChannelEn_B%u %s", b, en ? "= ADC1" : "= 0");
	ok = mic_sdw_w(swr, dev, SDW_DP1(b ? 0x30 : 0x20), n, en ? MIC_CH_MASK : 0, 0xff);
	v = en ? v | MIC_CH_MASK << 24 : v & ~(0xffu << 24);
	snprintf(n, sizeof(n), "DP2 PORT_CTRL_BANK(%u) channel enable %s", b, en ? "0x1" : "0");
	ok &= mic_wr(swr, SWR_DP_PORT_CTRL(MIC_M_PORT, b), n, v, 0xffffffffu);
	return ok;
}

/* sdw_prepare_stream + sdw_enable_stream */
static bool
mic_swr_up(const struct mic_blk *swr, unsigned dev)
{
	bool ok, sw;

	mr.prepared = mr.enabled = false;
	mic("%s: sdw_prepare_stream: program bank %u, bank switch\n", mic_tag, mr.curr ^ 1u);
	ok = mic_sdw_program(swr, dev, mr.curr ^ 1u);
	sw = mic_bank_switch(swr, dev, "prepare");
	mr.prepared = sw;               /* the switch was made: the stream's state is PREPARED */
	if (!ok || !sw) {
		return false;
	}
	mic("%s: sdw_enable_stream: program bank %u, ports on in it, bank switch\n", mic_tag, mr.curr ^ 1u);
	ok = mic_sdw_program(swr, dev, mr.curr ^ 1u);
	ok &= mic_sdw_ports(swr, dev, mr.curr ^ 1u, true);
	sw = mic_bank_switch(swr, dev, "enable");
	mr.enabled = sw;                /* ports may be on in the active bank: the down path must disable them */
	return ok && sw;
}

/*
 * The down path for the state reached (17r1c 31 Oct: prepare's switch done, enable not reached, and the old full
 * disable + deprepare left the bus one bank off): sdw_disable_stream only if the enable's switch was made (Linux:
 * state ENABLED), sdw_deprepare_stream if the prepare's was (qcom_snd_sdw_prepare deprepares after a failed enable;
 * hw_free disables, then deprepares). Each switch flips the bank, so the bus ends in the bank it started in.
 */
static bool
mic_swr_down(const struct mic_blk *swr, unsigned dev)
{
	bool ok = true;

	if (mr.enabled) {
		mic("%s: sdw_disable_stream: ports off in bank %u, program it, bank switch, ports off in bank %u\n", mic_tag,
		    mr.curr ^ 1u, mr.curr);
		ok &= mic_sdw_ports(swr, dev, mr.curr ^ 1u, false);
		ok &= mic_sdw_program(swr, dev, mr.curr ^ 1u);
		ok &= mic_bank_switch(swr, dev, "disable");
		ok &= mic_sdw_ports(swr, dev, mr.curr ^ 1u, false);
		mr.enabled = false;
	}
	if (mr.prepared) {
		mic("%s: sdw_deprepare_stream: program bank %u, bank switch\n", mic_tag, mr.curr ^ 1u);
		ok &= mic_sdw_program(swr, dev, mr.curr ^ 1u);
		ok &= mic_bank_switch(swr, dev, "deprepare");
		mr.prepared = false;
	}
	return ok;
}

static struct {
	uint32_t f_mux0, f_mux1, f_ctl, f_cfg0, f_vol, f_sec2, f_adpt, hpf_found;
	bool adpt;
} md;

/*
 * 17u: the capture gain, as the owner's Linux has it (UCM OnePlus-Pad4 HiFi.conf "Mic"): ADC1 Volume 14 (wcd939x.c analog_gain
 * TLV: 1.5 dB a step -> +21 dB; 14 = stock's maximum for this microphone), TX_DEC0 Volume 84 (lpass-tx-macro.c digital_gain,
 * S8: TX0_VOL_CTL = Volume - 84 dB -> 0 dB = stock's register value), MICBIAS1 2.7 V (DT qcom,micbias1-microvolt; AMIC1 <-
 * MIC BIAS1). Stock adds 14 dB after the codec in its DSP; so does Linux behind its echo canceller, under a limiter at -1 dBFS
 * (61-iceland-mic-gain.conf); P123-96 does it where the samples are taken (mic_take). NOT in the decimator (TX_DEC0 98, as
 * Linux 0.27r6 - 0.28-3 and the November test boots had it): there the speakers' own sound clipped the recording (r141).
 */
#define MIC_ADCVOL              14u
#define MIC_DECVOL              0u              /* dB over TX_DEC0 Volume 84 */

/* one line: the gain registers now (codec over the command FIFO, TX macro MMIO) against the wanted values */
static void
mic_gain_log(const struct mic_blk *swr, const struct mic_blk *txm, unsigned dev, const char *when)
{
	int32_t ch1, mb1, db, t;
	uint32_t vol, ctl, g;
	bool ok;

	if (hakios_icequiet(0x100u)) {
		return;                 /* (reads for a line nobody sees) */
	}
	ch1 = mic_cmd_read(swr, dev, 0x300e);
	mb1 = mic_cmd_read(swr, dev, 0x3022);
	vol = mic_rd(txm, TXM_TX0_VOL_CTL);
	ctl = mic_rd(txm, TXM_TX0_PATH_CTL);
	g = ch1 < 0 ? 0 : (uint32_t)ch1 & 0x1f;
	db = (int32_t)(int8_t)(uint8_t)vol;
	t = (int32_t)(g * 15) + db * 10;
	ok = ch1 >= 0 && g == MIC_ADCVOL && (vol & 0xff) == MIC_DECVOL;
	/* (round 6: the look before the writes is the codec's reset state, not a verdict: it says "written next") */
	mic("gain: %s: ANA_TX_CH1 0x300e %#x (ADC1 Volume %u = +%u.%u dB analog), ANA_MICB1 0x3022 %#x (VOUT %u = %u mV, "
	    "enable %u), TX0_VOL_CTL %#x (TX_DEC0 Volume %d = %+d dB), PGA_MUTE %u; total %+d.%d dB; wanted ADC1 %u, "
	    "TX_DEC0 %u: %s\n", when, ch1 < 0 ? 0 : (uint32_t)ch1, g, g * 15 / 10, g * 15 % 10, mb1 < 0 ? 0 : (uint32_t)mb1,
	    mb1 < 0 ? 0 : (uint32_t)mb1 & 0x3f, mb1 < 0 ? 0 : 1000 + 50 * ((uint32_t)mb1 & 0x3f),
	    mb1 < 0 ? 0 : ((uint32_t)mb1 >> 6) & 3, vol, 84 + db, db, (ctl >> 4) & 1,
	    t / 10, t < 0 ? -(t % 10) : t % 10, MIC_ADCVOL,
	    84 + MIC_DECVOL, ok ? "as wanted" : strcmp(when, "found") == 0 ? "before the writes (written next)" :
	    "NOT AS WANTED");
}

/* b: the mux kcontrols, the volume, hw_params */
static bool
mic_dec_mux(const struct mic_blk *txm)
{
	bool ok = true;

	md.f_mux0 = mic_rd(txm, TXM_ADC_MUX0_CFG0);
	md.f_mux1 = mic_rd(txm, TXM_ADC_MUX0_CFG1);
	md.f_ctl = mic_rd(txm, TXM_TX0_PATH_CTL);
	md.f_cfg0 = mic_rd(txm, TXM_TX0_PATH_CFG0);
	md.f_vol = mic_rd(txm, TXM_TX0_VOL_CTL);
	md.f_sec2 = mic_rd(txm, TXM_TX0_PATH_SEC2);
	md.f_adpt = mic_rd(txm, TXM_TX0_ADPT_CTRL);
	mic("r1c: txmacro DEC0 found: ADC_MUX0_CFG0 %#x, ADC_MUX0_CFG1 %#x, TX0_PATH_CTL %#x, TX0_PATH_CFG0 %#x, TX0_VOL_CTL "
	    "%#x, TX0_PATH_SEC2 %#x, TX0_ADPT_CTRL %#x\n", md.f_mux0, md.f_mux1, md.f_ctl, md.f_cfg0, md.f_vol, md.f_sec2,
	    md.f_adpt);
	ok &= mic_upd(txm, TXM_ADC_MUX0_CFG1, "ADC_MUX0_CFG1 TX DEC0 MUX = SWR_MIC", 0x3, 1);
	ok &= mic_upd(txm, TXM_TX0_PATH_CFG0, "TX0_PATH_CFG0 ADC_DMIC_SEL 0 (smic_sel_v9_2)", 0x80, 0);
	ok &= mic_upd(txm, TXM_ADC_MUX0_CFG0, "ADC_MUX0_CFG0 TX SMIC MUX0 = SWR_MIC0", 0xf, 1);
	ok &= mic_upd(txm, TXM_TX0_VOL_CTL, "TX0_VOL_CTL TX_DEC0 Volume 84 = +0 dB", 0xff, MIC_DECVOL);
	ok &= mic_upd(txm, TXM_TX0_PATH_CTL, "TX0_PATH_CTL PCM_RATE 48 kHz (tx_macro_hw_params)", 0xf, 4);
	return ok;
}

/* d: tx_macro_enable_dec PRE_PMU + POST_PMU for DEC0 (an AMIC: SWR_MIC) */
static bool
mic_dec_up(const struct mic_blk *txm, const struct mic_blk *va)
{
	uint32_t vol;
	bool ok = true;

	md.adpt = false;
	if (va != NULL && va->va != 0) {
		uint32_t id0 = mic_rd(va, 0xc0), id1 = mic_rd(va, 0xc4), id2 = mic_rd(va, 0xc8), maj = id0 & 0xff,
		    min = (id2 >> 4) & 0xf;

		md.adpt = ((id1 >> 3) & 1) && maj == 2 && min >= 8 && min <= 9;
		mic("r1c: vamacro CORE_ID_0 %#x, _1 %#x, _2 %#x: LPASS codec v%u.%u.%u%s -> ADPT_CTRL %s\n", id0, id1, id2, maj,
		    min, id2 & 0xf, ((id1 >> 3) & 1) ? "" : " (NO VA macro bit)", md.adpt ? "written 0 (>= 2.8)" :
		    "left alone (< 2.8 or unknown)");
	} else {
		mic("r1c: the VA macro is not mapped: codec version unknown, ADPT_CTRL left alone\n");
	}
	ok &= mic_upd(txm, TXM_TX0_PATH_CFG0, "TX0_PATH_CFG0 ADC_MODE = dec_mode 0 (PRE_PMU)", 0x6, 0);
	ok &= mic_upd(txm, TXM_TX0_PATH_CTL, "TX0_PATH_CTL PGA_MUTE 1 (PRE_PMU)", 0x10, 0x10);
	if (md.adpt) {
		ok &= mic_wr(txm, TXM_TX0_ADPT_CTRL, "TX0_ADPT_CTRL 0 (POST_PMU, codec >= 2.8)", 0, 0xff);
	}
	ok &= mic_upd(txm, TXM_TX0_PATH_CTL, "TX0_PATH_CTL CLK_EN 1 (POST_PMU: the decimator runs)", 0x20, 0x20);
	md.hpf_found = (mic_rd(txm, TXM_TX0_PATH_CFG0) >> 5) & 3;
	if (md.hpf_found != 2) {
		ok &= mic_upd(txm, TXM_TX0_PATH_CFG0, "TX0_PATH_CFG0 HPF_CUT 150 Hz", 0x60, 2u << 5);
		ok &= mic_upd(txm, TXM_TX0_PATH_SEC2, "TX0_PATH_SEC2 HPF F_CHANGE 1 ZERO_GATE 0", 0x3, 0x2);
		ok &= mic_upd(txm, TXM_TX0_PATH_SEC2, "TX0_PATH_SEC2 HPF F_CHANGE 0 ZERO_GATE 1", 0x3, 0x1);
		delay_for_interval(6, NSEC_PER_MSEC);
	}
	vol = mic_rd(txm, TXM_TX0_VOL_CTL);
	ok &= mic_wr(txm, TXM_TX0_VOL_CTL, "TX0_VOL_CTL rewritten (gain after the enable)", vol, 0xff);
	return ok;
}

/* tx_macro_tx_hpf_corner_freq_callback (300 ms after the enable; an AMIC) */
static bool
mic_dec_hpf_work(const struct mic_blk *txm)
{
	bool ok = true;

	if (md.hpf_found == 2) {
		return true;
	}
	ok &= mic_upd(txm, TXM_TX0_PATH_CFG0, "TX0_PATH_CFG0 HPF_CUT back as found (hpf work)", 0x60, md.hpf_found << 5);
	ok &= mic_upd(txm, TXM_TX0_PATH_SEC2, "TX0_PATH_SEC2 F_CHANGE 1 ZERO_GATE 0 (hpf work)", 0x3, 0x2);
	ok &= mic_upd(txm, TXM_TX0_PATH_SEC2, "TX0_PATH_SEC2 F_CHANGE 0 ZERO_GATE 1 (hpf work)", 0x3, 0x1);
	return ok;
}

/* f: PRE_PMD / POST_PMD, then every DEC0 register as found */
static void
mic_dec_down(const struct mic_blk *txm, bool pmd)
{
	if (pmd) {
		(void)mic_upd(txm, TXM_TX0_PATH_CTL, "TX0_PATH_CTL PGA_MUTE 1 (PRE_PMD)", 0x10, 0x10);
		(void)mic_upd(txm, TXM_TX0_PATH_CTL, "TX0_PATH_CTL CLK_EN 0 (POST_PMD)", 0x20, 0);
		(void)mic_upd(txm, TXM_TX0_PATH_CFG0, "TX0_PATH_CFG0 ADC_MODE 0 (POST_PMD)", 0x6, 0);
		(void)mic_upd(txm, TXM_TX0_PATH_CTL, "TX0_PATH_CTL PGA_MUTE 0 (POST_PMD)", 0x10, 0);
	}
	(void)mic_upd(txm, TXM_TX0_PATH_SEC2, "TX0_PATH_SEC2 back", 0xff, md.f_sec2);
	(void)mic_upd(txm, TXM_TX0_VOL_CTL, "TX0_VOL_CTL back", 0xff, md.f_vol);
	(void)mic_upd(txm, TXM_TX0_PATH_CFG0, "TX0_PATH_CFG0 back", 0xff, md.f_cfg0);
	(void)mic_upd(txm, TXM_TX0_PATH_CTL, "TX0_PATH_CTL back", 0xff, md.f_ctl);
	(void)mic_upd(txm, TXM_ADC_MUX0_CFG0, "ADC_MUX0_CFG0 back", 0xff, md.f_mux0);
	(void)mic_upd(txm, TXM_ADC_MUX0_CFG1, "ADC_MUX0_CFG1 back", 0xff, md.f_mux1);
	if (md.adpt) {
		(void)mic_wr(txm, TXM_TX0_ADPT_CTRL, "TX0_ADPT_CTRL back", md.f_adpt, 0xff);
	}
}

static void
mic_r1c_status(const struct mic_blk *swr, const struct mic_blk *txm, unsigned dev, const char *when)
{
	if (hakios_icequiet(0x100u)) {
		return;
	}
	mic("r1c: %s: swr2 LINK_STATUS %#x, MCP_STATUS %#x (bank %u), INT_STATUS %#x, CMD_FIFO_STATUS %#x, MCP_SLV_STATUS "
	    "%#x; DP2 PORT_CTRL b0 %#x b1 %#x, PORT_CTRL_2 b0 %#x b1 %#x, HCTRL b0 %#x b1 %#x\n", when,
	    mic_rd(swr, SWR_LINK_STATUS), mic_rd(swr, SWR_MCP_STATUS), mic_rd(swr, SWR_MCP_STATUS) & 1,
	    mic_rd(swr, SWR_INT_STATUS), mic_rd(swr, SWR_CMD_FIFO_STATUS), mic_rd(swr, SWR_MCP_SLV_STATUS),
	    mic_rd(swr, SWR_DP_PORT_CTRL(MIC_M_PORT, 0)), mic_rd(swr, SWR_DP_PORT_CTRL(MIC_M_PORT, 1)),
	    mic_rd(swr, SWR_DP_PORT_CTRL_2(MIC_M_PORT, 0)), mic_rd(swr, SWR_DP_PORT_CTRL_2(MIC_M_PORT, 1)),
	    mic_rd(swr, SWR_DP_HCTRL(MIC_M_PORT, 0)), mic_rd(swr, SWR_DP_HCTRL(MIC_M_PORT, 1)));
	/* (17r2c: no SCP_FrameCtrl reads here either: not acknowledged on this WCD, they set INT_STATUS bit 19) */
	mic("r1c: %s: slave DP1 Int %#x, PrepareStatus %#x, ChannelEn_B0 %#x _B1 %#x; swr2 INT_STATUS now %#x\n", when,
	    mic_cmd_read(swr, dev, SDW_DP1(0x00)), mic_cmd_read(swr, dev, SDW_DP1(0x04)),
	    mic_cmd_read(swr, dev, SDW_DP1(0x20)), mic_cmd_read(swr, dev, SDW_DP1(0x30)), mic_rd(swr, SWR_INT_STATUS));
	mic("r1c: %s: txmacro TX0_PATH_CTL %#x, TX0_PATH_CFG0 %#x, TX0_VOL_CTL %#x, TX0_PATH_SEC2 %#x, ADC_MUX0_CFG0 %#x "
	    "CFG1 %#x\n", when, mic_rd(txm, TXM_TX0_PATH_CTL), mic_rd(txm, TXM_TX0_PATH_CFG0), mic_rd(txm, TXM_TX0_VOL_CTL),
	    mic_rd(txm, TXM_TX0_PATH_SEC2), mic_rd(txm, TXM_ADC_MUX0_CFG0), mic_rd(txm, TXM_ADC_MUX0_CFG1));
}

/*
 * ---- 17r2 (once 17r1c's stream and decimator are up) ------------------------------------------------------------------
 * The DSP's capture graphs as Linux opens them for MultiMedia3 <- TX_CODEC_DMA_TX_3 (the Pad's topology, OnePlus-Pad4.m4
 * of iceland-mainline/audio/topology, m4-expanded with audioreach-topology 993a17d: device120 = DEVICE_SG_ADD
 * subgraph-device-codec-dma-capture TX_CODEC_DMA_TX_3, LPAIF_INTF_TYPE_RXTX, CODEC_INTF_IDX_TX3, sg / container
 * 0x4009, modules from 0x6090; stream2 = STREAM_SG_PCM_ADD subgraph-stream-capture MultiMedia3, sg / container 0x4003,
 * modules from 0x6020; the route "MultiMedia3 Mixer, TX_CODEC_DMA_TX_3, device120.logger1"):
 *   back end sub-graph 0x4009 (perf 2, direction TX 1, scenario capture 2), container 0x4009 (GC 0x0B001001, graph
 *     position 0x4, stack 8192, ADSP): CODEC_DMA_SOURCE 0x07001024 iid 0x6090 (0 in / 1 out; hw if type 1, index 4,
 *     fixed point) -> DATA_LOGGING 0x0700101A iid 24721 (code 0x19ab, tap 1, mode 0); 0x6090:1 -> 24721:2;
 *   stream sub-graph 0x4003 (the same properties), container 0x4003: DATA_LOGGING iid 0x6020 (code 0x19af) -> MFC
 *     0x07001015 24609 -> PCM_CNV 0x07001003 24610 (interleaved) -> PCM_ENC 0x07001004 24611 (interleaved) ->
 *     RD_SHARED_MEM_EP 0x07001001 24612 (1 in / 0 out); and the FE-BE connection 24721:1 -> 0x6020:2, which
 *     topology.c audioreach_connect_sub_graphs puts into the mixer's graph = the stream's (MultiMedia3 Mixer's data is
 *     stream2.sub_graph1) and audioreach_populate_graph lists first.
 * Linux's order (DPCM capture): q6apm_lpass_dai_startup opens the back end's graph first ("source graph first"),
 * q6apm_dai_open the stream's; the buffer map (q6apm_dai_memory_map at pcm_new: q6apm_map_memory_fixed_region, token =
 * the front end's graph id 2, address = IOVA | sid << 32 with the same q6apm-dais SID 0x1001 & 0xf = 1 as playback --
 * one q6apm-dais node serves both directions, so C2's bank 7 / SMR 9 / 10 serve capture unchanged, beside the speakers);
 * hw_params: the back end 48 kHz / S16_LE / 1 ch (sc8280xp_be_hw_params_fixup: TX_CODEC_DMA_TX_3 channels min 1; the
 * front end asks 1), q6dma_hw_params' default channel map FL; prepare: the back end (q6apm_lpass_dai_prepare:
 * q6apm_graph_media_format_pcm = audioreach_codec_dma_set_media_format: HW_EP_MF {48000, 16, 1, fixed point} + FRAME_
 * SIZE_FACTOR 1 + CODEC_DMA_INTF_CFG {RXTX 1, TX3 4, active channels 0x1} + HW_EP_POWER_MODE 0 in one SET_CFG; LOG:
 * PARAM_ID_MODULE_ENABLE 1, then DATA_LOGGING_CONFIG; GRAPH_PREPARE), then the front end (q6apm_dai_prepare: LOG, MFC
 * output 48 kHz / 16 bit / 1 ch FL, PCM_CNV and PCM_ENC PCM_OUTPUT_FORMAT_CFG 16 bit interleaved 1 ch FL; the
 * shared-memory endpoint gets nothing for capture (audioreach_set_media_format has no RD_SHARED_MEM_EP case);
 * GRAPH_PREPARE, GRAPH_START, then q6apm_read for every period: DATA_CMD_RD_SH_MEM_EP_DATA_BUFFER_V2 from the graph's
 * GPR port to 24612, token = the buffer index); trigger START: q6apm_lpass_dai_trigger -> the back end's GRAPH_START.
 * No PRM clock beyond level E's: the codec-DMA back end requests none (q6apm-lpass-dais.c: clocks only for the
 * MI2S / TDM ports), the TX macro's MCLK / macro / dcodec votes are E's (no NPL clock in this DT).
 * Buffers: 8 periods of 7680 bytes (3840 frames = 80 ms: q6apm_dai_hardware_capture period >= 6144 bytes, 480-frame
 * step) in the window behind the speakers' (IOVA 0x10010000); each "done" (DATA_CMD_RSP_RD_SH_MEM_EP_DATA_BUFFER_V2) checked
 * (token, address, status), the slot invalidated (dc civac: the CPU never writes it after the setup's clean) and read, then
 * queued again (event_handler: q6apm_read while running) by the sound service's loop (mic_take). Down (DSP side first, so no
 * SMMU-mapped DMA is live when anything else changes; Linux's hw_free stops SoundWire before the graphs close): no more
 * reads; the back end's GRAPH_STOP + GRAPH_CLOSE (q6apm_lpass_dai_shutdown; dpcm_fe_dai_shutdown closes the back
 * ends first), the stream's GRAPH_STOP + GRAPH_CLOSE (q6apm_dai_close), 100 ms for late answers, SHARED_MEM_UNMAP_REGIONS,
 * the window zeroed; then 17r1c's down path.
 */
#define R2_PORT                 0x10000003u     /* our graph's GPR port (the speakers' 0x10000001, DisplayPort's 0x10000002) */
#define R2_BE_SG                0x4009u
#define R2_BE_IID_CDMA          0x6090u
#define R2_BE_IID_LOG           24721u
#define R2_FE_SG                0x4003u
#define R2_FE_IID_LOG           0x6020u
#define R2_FE_IID_MFC           24609u
#define R2_FE_IID_CNV           24610u
#define R2_FE_IID_ENC           24611u
#define R2_FE_IID_RDSH          24612u
#define R2_FE_GRAPH_ID          2u              /* MultiMedia3's front end dai id */
#define R2_PERIOD               7680u
#define R2_PERIODS              8u
#define R2_WIN                  960u
#define DATA_CMD_RD_SH_V2       0x0400100Bu

/* round(32768 x 10^(-d/20)), d = 0..96: the dBFS of a peak / RMS by lookup (no floating point here) */
static const uint16_t mic_db_t[97] = {
	32768, 29205, 26029, 23198, 20675, 18427, 16423, 14637, 13045, 11627, 10362, 9235, 8231, 7336, 6538, 5827, 5193,
	4629, 4125, 3677, 3277, 2920, 2603, 2320, 2068, 1843, 1642, 1464, 1305, 1163, 1036, 924, 823, 734, 654, 583, 519,
	463, 413, 368, 328, 292, 260, 232, 207, 184, 164, 146, 130, 116, 104, 92, 82, 73, 65, 58, 52, 46, 41, 37, 33, 29,
	26, 23, 21, 18, 16, 15, 13, 12, 10, 9, 8, 7, 7, 6, 5, 5, 4, 4, 3, 3, 3, 2, 2, 2, 2, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
};

static int
mic_dbfs(uint32_t x)
{
	if (x == 0) {
		return -99;
	}
	for (int d = 0; d < 97; d++) {
		if (x >= mic_db_t[d]) {
			return -d;
		}
	}
	return -97;
}

static uint32_t
mic_isqrt(uint64_t v)
{
	uint64_t r = 0, bit = 1ull << 62;

	while (bit > v) {
		bit >>= 2;
	}
	while (bit != 0) {
		if (v >= r + bit) {
			v -= r + bit;
			r = (r >> 1) + bit;
		} else {
			r >>= 1;
		}
		bit >>= 2;
	}
	return (uint32_t)r;
}

/* audioreach_alloc_graph_pkt for one capture sub-graph / container (sizes as audioreach.c's PSIZE macros) */
static uint32_t
r2_graph(uint8_t *b, uint32_t sg, uint32_t n, const uint32_t (*mods)[4], uint32_t nconn, const uint32_t (*conn)[4])
{
	uint8_t *o = b;
	uint32_t ml = 32 + 8 * n, mp = (20 + 24 * n + 7) & ~7u, mc = (20 + 16 * nconn + 7) & ~7u;

	bzero(b, 64 + 80 + ml + mp + mc);
	au_param(&o, APM_IID, 0x08001001, 64 - 16);                    /* sub-graph */
	au_put(&o, 1);
	au_put(&o, sg); au_put(&o, 3);
	au_put(&o, 0x0800100E); au_put(&o, 4); au_put(&o, AU_PERF_LOW_LATENCY);
	au_put(&o, 0x0800100F); au_put(&o, 4); au_put(&o, 1);          /* direction TX */
	au_put(&o, 0x08001010); au_put(&o, 4); au_put(&o, 2);          /* scenario: capture */
	au_param(&o, APM_IID, 0x08001000, 80 - 16);                    /* container (id = the sub-graph's, topology) */
	au_put(&o, 1);
	au_put(&o, sg); au_put(&o, 4);
	au_put(&o, 0x08001011); au_put(&o, 8); au_put(&o, 1); au_put(&o, AU_CONT_TYPE_GC);
	au_put(&o, 0x08001012); au_put(&o, 4); au_put(&o, 4);                          /* graph position 0x4 (topology) */
	au_put(&o, 0x08001013); au_put(&o, 4); au_put(&o, 8192);                       /* stack size */
	au_put(&o, 0x08001014); au_put(&o, 4); au_put(&o, 2);                          /* processor domain: ADSP */
	au_param(&o, APM_IID, 0x08001002, ml - 16);                    /* module list */
	au_put(&o, 1);
	au_put(&o, sg); au_put(&o, sg); au_put(&o, n);
	for (uint32_t i = 0; i < n; i++) {
		au_put(&o, mods[i][0]); au_put(&o, mods[i][1]);
	}
	au_param(&o, APM_IID, 0x08001003, mp - 16);                    /* module properties: port info */
	au_put(&o, n);
	for (uint32_t i = 0; i < n; i++) {
		au_put(&o, mods[i][1]); au_put(&o, 1); au_put(&o, 0x08001015); au_put(&o, 8); au_put(&o, mods[i][2]);
		au_put(&o, mods[i][3]);
	}
	o = b + 64 + 80 + ml + mp;
	au_param(&o, APM_IID, 0x08001004, mc - 16);                    /* connections */
	au_put(&o, nconn);
	for (uint32_t i = 0; i < nconn; i++) {
		au_put(&o, conn[i][0]); au_put(&o, conn[i][1]); au_put(&o, conn[i][2]); au_put(&o, conn[i][3]);
	}
	return 64 + 80 + ml + mp + mc;
}

static bool
r2_call(uint32_t opcode, const uint8_t *b, uint32_t n, const char *what)
{
	int32_t s = gpr_call(NULL, APM_IID, opcode, b, n, 0xffffffffu, what);

	micok(s == 0, "r2: APM %s: %s (status %#x)\n", what, s == 0 ? "OK" : s == -1 ? "NO ANSWER" : "REFUSED", s);
	return s == 0;
}

/* audioreach_logging_set_media_format's pair: PARAM_ID_MODULE_ENABLE, then PARAM_ID_DATA_LOGGING_CONFIG */
static bool
r2_log(uint32_t iid, uint32_t code, const char *what)
{
	uint8_t b[32], *o = b;
	bool ok;

	au_param(&o, iid, 0x08001026, 4);
	au_put(&o, 1);
	ok = r2_call(APM_CMD_SET_CFG_, b, 20, what);
	o = b;
	au_param(&o, iid, 0x08001031, 12);
	au_put(&o, code); au_put(&o, 1); au_put(&o, 0);
	return ok && r2_call(APM_CMD_SET_CFG_, b, 28, what);
}

/* audioreach_pcm_set_media_format: PARAM_ID_PCM_OUTPUT_FORMAT_CFG, 16 bit, interleaved (topology), 1 ch FL */
static bool
r2_pcm(uint32_t iid, const char *what)
{
	uint8_t b[48], *o = b;

	bzero(b, sizeof(b));
	au_param(&o, iid, 0x08001008, 48 - 16);
	au_put(&o, 1); au_put(&o, 0x09001000); au_put(&o, 20);
	au_put16(&o, 16); au_put16(&o, 1); au_put16(&o, 16); au_put16(&o, 15);
	au_put16(&o, 1); au_put16(&o, 1); au_put16(&o, 0); au_put16(&o, 1);
	*o++ = 1;                                                       /* FL */
	return r2_call(APM_CMD_SET_CFG_, b, 48, what);
}

/* a packet of the microphone's thread, through the sound service's loop (defined with the thread, below) */
static int32_t mic_ask(uint32_t *pkt, uint32_t len, uint32_t opcode, uint32_t rsp, uint32_t *word);

/* q6apm_read: one period to the RD_SHARED_MEM_EP (header + data_cmd_rd_sh_mem_ep_data_buffer_v2) */
#define R2_READ_WORDS           14
static void
r2_read(uint32_t w[R2_READ_WORDS], uint32_t slot, uint32_t handle)
{
	uint64_t a = C2_DSP_ADDR + C2_BUF_SIZE + (uint64_t)slot * R2_PERIOD;    /* tagged as q6apm-dai's prtd->phys */

	bzero(w, R2_READ_WORDS * 4);
	w[0] = 0 | 6u << 4 | (R2_READ_WORDS * 4u) << 8;
	w[1] = GPR_DOMAIN_ADSP | GPR_DOMAIN_APPS << 8;
	w[2] = R2_PORT;
	w[3] = R2_FE_IID_RDSH;
	w[4] = slot;                    /* token: the buffer index */
	w[5] = DATA_CMD_RD_SH_V2;
	w[6] = (uint32_t)a;
	w[7] = (uint32_t)(a >> 32);
	w[8] = handle;
	w[9] = R2_PERIOD;
}

/*
 * 17r2c: the DSP side in Linux's DPCM capture order, interleaved with 17r1c's codec side (17r2b ran the whole DSP side
 * after the codec side was up and got no buffer):
 *   startup: q6apm_dai_pcm_new's map, q6apm_lpass_dai_startup (back end GRAPH_OPEN), q6apm_dai_open (stream
 *     GRAPH_OPEN) -- before hw_params / prepare;
 *   back end prepare (__soc_pcm_prepare of the BE): snd_soc_link_prepare = qcom_snd_sdw_prepare (SoundWire prepare +
 *     enable: 17r1c), then q6apm_lpass_dai_prepare (codec DMA / LOG media formats, GRAPH_PREPARE), then the DAPM stream
 *     event (the decimator, tx_swr_ctrl) and mute_stream(0);
 *   front end prepare (q6apm_dai_prepare: media formats, GRAPH_PREPARE, GRAPH_START, the reads);
 *   trigger START: the back end's GRAPH_START (q6apm_lpass_dai_trigger);
 *   then the recording (the TX macro's HPF work 300 ms into it), then the close (DSP side first: no SMMU-mapped DMA
 *   while anything else changes).
 */
static struct {
	uint32_t handle, bad, peak, full;       /* bad .. sumsq: the loop's counts of this recording (mic_take) */
	uint64_t frames, sumsq;
	bool mapped, be_open, fe_open, be_started, fe_started;
} r2;
static volatile uint64_t mic_last_us;           /* the latest buffer the DSP filled */
static const char *volatile mic_why;            /* the loop's reason to end the recording; NULL: none */

/*
 * ---- The ring between the sound service's loop (mic_take fills it, 80 ms at a time) and macOS's "Mic" device -------------
 * 16-bit, one channel, 48 kHz, as the graph gives it. Nothing reads it but redwood_audio_capture (the device's engine): the
 * iPadOS time's /dev/redwood-mic, readable by every program, is gone (P123-96): macOS decides who may record.
 */
#define MSV_RING_FRAMES         16384           /* 341 ms; a power of two */
static int16_t *msv_ring;
static volatile uint64_t msv_written, msv_from;  /* all frames so far; the first one of the recording's path that is up */
static uint64_t msv_read;
static volatile uint32_t msv_live;
/*
 * w4-audio round 7: the two numbers behind the IOAudio2 microphone's stop line (iokit/Native/IcelandAudio). msv_take's
 * overrun clamp drops two very different things: frames the reader was too slow for (a loss while it is reading,
 * ice_icemic_skipped) and, at its first read after priming, the backlog that had piled up before it read at all (that one
 * said 1749120 frames in a 30 s recording, though nothing was lost: the DSP had been filling the ring). The backlog is counted
 * apart, for information.
 */
volatile uint64_t ice_icemic_skipped;   /* frames the clamp dropped while the reader was already primed */
volatile uint64_t ice_icemic_backlog;   /* frames the clamp dropped at the reader's first read (the priming clamp) */
/* 17t2: userland sees when the microphone and the speaker service are live: sysctl kern.icemic_live / icesnd_live */
static int ice_mic_live;
SYSCTL_INT(_kern, OID_AUTO, icemic_live, CTLFLAG_RD | CTLFLAG_LOCKED, &ice_mic_live, 0, "iceland mic service live");

/* P123-95: root's `sysctl kern.icesnd_live=0' starts a live sound service anew (it ends as failed: snd_again) */
static int
snd_live_sysctl(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	int want = 1, changed = 0, error = sysctl_io_number(req, ice_snd_live, sizeof(int), &want, &changed);

	if (error == 0 && changed && want == 0) {
		ice_snd_live = 0;
	}
	return error;
}
SYSCTL_PROC(_kern, OID_AUTO, icesnd_live, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, 0, 0, snd_live_sysctl, "I",
    "iceland sound service live (write 0: start it anew)");
static bool msv_primed;

/*
 * w4-audio (macOS): redwood-audio's capture source (redwood_audio_set_source), which the IOAudio2 "Mic" device asks one 5 ms
 * period at a time (iokit/Native/IcelandAudio, icesnddev=2). The DSP gives 80 ms buffers (R2_PERIOD), so this reader gives
 * nothing until 120 ms have come (and again after it ran dry), which leaves it 80 to 160 ms behind the DSP; the oldest is
 * skipped when more than 240 ms wait.
 * Round 7: the clamp's drop counts as skipped only while the reader is primed (the first read's backlog is told apart), and
 * only an empty ring un-primes -- a short-but-nonzero read is not a gap.
 */
#define MSV_TAKE_PRIME          5760u           /* 120 ms */
#define MSV_TAKE_MOST           11520u          /* 240 ms */
static uint32_t
msv_take(int16_t *mono, uint32_t count)
{
	uint64_t written = __atomic_load_n(&msv_written, __ATOMIC_ACQUIRE), avail;
	uint32_t given = 0;

	if (!__atomic_load_n(&msv_live, __ATOMIC_ACQUIRE)) {
		return 0;
	}
	if (msv_read < msv_from) {              /* P123-96: what an earlier path left behind is not this recording's */
		msv_read = msv_from;
		msv_primed = false;
	}
	avail = written - msv_read;
	if (avail > MSV_TAKE_MOST) {
		uint64_t dropped = avail - MSV_TAKE_PRIME;

		if (msv_primed) {
			ice_icemic_skipped += dropped;
		} else {
			ice_icemic_backlog = dropped;
		}
		msv_read = written - MSV_TAKE_PRIME;
		avail = MSV_TAKE_PRIME;
	}
	if (!msv_primed) {
		if (avail < MSV_TAKE_PRIME) {
			return 0;
		}
		msv_primed = true;
	}
	if (avail == 0) {
		/* a gap, not a short read: 120 ms have to come again before this reader is served (round 7: a short-but-nonzero
		 * read used to un-prime here too, and the next calls gave 0 until the ring had 120 ms in it) */
		msv_primed = false;
	}
	while (given < count && avail > 0) {
		mono[given++] = msv_ring[msv_read % MSV_RING_FRAMES];
		msv_read++;
		avail--;
	}
	return given;
}

/* startup: the window given to the DSP, both GRAPH_OPENs */
static bool
r2_startup(void)
{
	static const uint32_t be_mods[2][4] = {
		{ 0x07001024u, R2_BE_IID_CDMA, 0, 1 }, { 0x0700101Au, R2_BE_IID_LOG, 1, 1 },
	}, be_conn[1][4] = {
		{ R2_BE_IID_CDMA, 1, R2_BE_IID_LOG, 2 },
	}, fe_mods[5][4] = {
		{ 0x0700101Au, R2_FE_IID_LOG, 1, 1 }, { 0x07001015u, R2_FE_IID_MFC, 1, 1 }, { 0x07001003u, R2_FE_IID_CNV, 1, 1 },
		{ 0x07001004u, R2_FE_IID_ENC, 1, 1 }, { 0x07001001u, R2_FE_IID_RDSH, 1, 0 },
	}, fe_conn[5][4] = {
		{ R2_BE_IID_LOG, 1, R2_FE_IID_LOG, 2 }, { R2_FE_IID_LOG, 1, R2_FE_IID_MFC, 2 }, { R2_FE_IID_MFC, 1, R2_FE_IID_CNV, 2 },
		{ R2_FE_IID_CNV, 1, R2_FE_IID_ENC, 2 }, { R2_FE_IID_ENC, 1, R2_FE_IID_RDSH, 2 },
	};
	const uint64_t a = C2_DSP_ADDR + C2_BUF_SIZE;
	uint8_t b[560];
	uint32_t w[15] = { 0 }, n;              /* c2_dsp_map's packet, for the second window */
	int32_t s;

	w[0] = 0 | 6u << 4 | (uint32_t)sizeof(w) << 8;
	w[1] = GPR_DOMAIN_ADSP | GPR_DOMAIN_APPS << 8;
	w[2] = APM_IID;
	w[3] = APM_IID;
	w[4] = R2_FE_GRAPH_ID;
	w[5] = 0x0100100Cu;
	w[6] = 3u | 1u << 16;                   /* SHMEM8_4K pool, one region */
	w[8] = (uint32_t)a;
	w[9] = (uint32_t)(a >> 32);
	w[10] = C2_MIC_SIZE;
	s = mic_ask(w, sizeof(w), w[5], 0x02001001u, &r2.handle);
	r2.mapped = s == 0 && r2.handle != 0;
	micok(r2.mapped, "r2: SHARED_MEM_MAP_REGIONS of the second window (IOVA %#llx, 64 KB, token %u): handle %#x, status %#x: "
	    "%s\n", C2_IOVA + C2_BUF_SIZE, R2_FE_GRAPH_ID, r2.handle, s, r2.mapped ? "OK" : "NOT TAKEN");
	if (!r2.mapped) {
		return false;
	}
	n = r2_graph(b, R2_BE_SG, 2, be_mods, 1, be_conn);
	r2.be_open = r2_call(APM_CMD_GRAPH_OPEN_, b, n,
	    "GRAPH_OPEN back end 0x4009 (CODEC_DMA_SOURCE 0x6090 -> LOG 24721) (q6apm_lpass_dai_startup)");
	if (!r2.be_open) {
		return false;
	}
	n = r2_graph(b, R2_FE_SG, 5, fe_mods, 5, fe_conn);
	r2.fe_open = r2_call(APM_CMD_GRAPH_OPEN_, b, n, "GRAPH_OPEN stream 0x4003 (LOG -> MFC -> CNV -> ENC -> RD_SH "
	    "24612) + FE-BE 24721:1 -> 0x6020:2 (q6apm_dai_open)");
	return r2.fe_open;
}

/* q6apm_lpass_dai_prepare (after qcom_snd_sdw_prepare, before the DAPM stream event) */
static bool
r2_be_prepare(void)
{
	uint8_t b[112], *o;
	uint32_t n;
	bool ok;

	bzero(b, sizeof(b));
	o = b;
	au_param(&o, R2_BE_IID_CDMA, 0x08001017, 32 - 16);             /* PARAM_ID_HW_EP_MF_CFG */
	au_put(&o, 48000); au_put16(&o, 16); au_put16(&o, 1); au_put(&o, 1);
	o = b + 32;
	au_param(&o, R2_BE_IID_CDMA, 0x08001018, 24 - 16);             /* PARAM_ID_HW_EP_FRAME_SIZE_FACTOR */
	au_put(&o, 1);
	o = b + 56;
	au_param(&o, R2_BE_IID_CDMA, 0x08001063, 32 - 16);             /* PARAM_ID_CODEC_DMA_INTF_CFG */
	au_put(&o, 1); au_put(&o, 4); au_put(&o, 0x1);
	o = b + 88;
	au_param(&o, R2_BE_IID_CDMA, 0x08001176, 24 - 16);             /* PARAM_ID_HW_EP_POWER_MODE_CFG */
	au_put(&o, 0);
	ok = r2_call(APM_CMD_SET_CFG_, b, 112, "SET_CFG back end codec DMA: 48 kHz / 16 bit / 1 ch, frame factor 1, "
	    "RXTX TX3 channels 0x1, power mode 0");
	ok = ok && r2_log(R2_BE_IID_LOG, 0x19ab, "back end LOG 24721 enable / code 0x19ab tap 1");
	if (ok) {
		n = au_mgmt(b, R2_BE_SG);
		ok = r2_call(APM_CMD_GRAPH_PREPARE_, b, n, "GRAPH_PREPARE back end 0x4009");
	}
	return ok;
}

/* q6apm_dai_prepare (media formats, PREPARE, START, the reads), then trigger START: the back end's GRAPH_START */
static bool
r2_fe_start(void)
{
	uint8_t b[48], *o;
	uint32_t n, w[R2_READ_WORDS];
	bool ok;

	ok = r2_log(R2_FE_IID_LOG, 0x19af, "stream LOG 0x6020 enable / code 0x19af tap 1");
	if (ok) {
		bzero(b, sizeof(b));
		o = b;
		au_param(&o, R2_FE_IID_MFC, 0x08001024, 12);
		au_put(&o, 48000); au_put16(&o, 16); au_put16(&o, 1); au_put16(&o, 1);
		ok = r2_call(APM_CMD_SET_CFG_, b, 28, "SET_CFG stream MFC 24609 output 48 kHz / 16 bit / 1 ch FL");
	}
	ok = ok && r2_pcm(R2_FE_IID_CNV, "SET_CFG stream PCM converter 24610: 16 bit, interleaved, 1 ch FL");
	ok = ok && r2_pcm(R2_FE_IID_ENC, "SET_CFG stream PCM encoder 24611: 16 bit, interleaved, 1 ch FL");
	if (ok) {
		n = au_mgmt(b, R2_FE_SG);
		ok = r2_call(APM_CMD_GRAPH_PREPARE_, b, n, "GRAPH_PREPARE stream 0x4003");
	}
	if (ok) {
		n = au_mgmt(b, R2_FE_SG);
		r2.fe_started = r2_call(APM_CMD_GRAPH_START_, b, n, "GRAPH_START stream 0x4003");
		ok = r2.fe_started;
	}
	for (uint32_t s = 0; ok && s < R2_PERIODS; s++) {      /* "Queue the buffers for Capture ONLY after graph is started" */
		r2_read(w, s, r2.handle);
		ok = mic_ask(w, sizeof(w), 0, 0, NULL) == 0;
	}
	if (ok) {
		n = au_mgmt(b, R2_BE_SG);
		r2.be_started = r2_call(APM_CMD_GRAPH_START_, b, n, "GRAPH_START back end 0x4009 (trigger START)");
		ok = r2.be_started;
	}
	return ok;
}

/*
 * INST17R8 N-13 (icemic_level, built in by iokit/Native/IcelandAudio/IcelandAudioDevice.cpp's code default): the "Mic" device's
 * input level as a dB offset on the TX path this capture runs, Fedora's UCM default (OnePlus-Pad4 HiFi.conf "Mic"): AMIC1 (the
 * bottom microphone) -> WCD9395 ADC1 -> swr2 -> TX macro DEC0. The gain is TX0_VOL_CTL (TX_DEC0 Volume, S8 dB, 1 dB steps):
 * the offset, 0 (the UCM level: never above it) .. -84 (the register's floor). Written only by the
 * microphone's thread while a recording runs, as Linux writes the "TX_DEC0 Volume" kcontrol
 * (lpass-tx-macro.c digital_gain: method only); ADC1 Volume (14) and MIC BIAS1 stay. A level set while no capture runs is
 * written when the next one starts.
 */
static volatile int32_t ice_mic_level_db;
static volatile uint32_t ice_mic_level_seq;
static uint32_t ice_mic_level_lines;

void iceland_mic_level_set(int32_t db);
void
iceland_mic_level_set(int32_t db)
{
	ice_mic_level_db = db > 0 ? 0 : db < -84 ? -84 : db;
	__atomic_add_fetch(&ice_mic_level_seq, 1, __ATOMIC_RELEASE);
}

static void
mic_level_apply(const struct mic_blk *txm, uint32_t *applied)
{
	uint32_t seq = __atomic_load_n(&ice_mic_level_seq, __ATOMIC_ACQUIRE), was;
	int32_t v;

	if (seq == *applied) {
		return;
	}
	*applied = seq;
	v = (int32_t)MIC_DECVOL + ice_mic_level_db;
	was = mic_rd(txm, TXM_TX0_VOL_CTL);
	mwr(txm->va + TXM_TX0_VOL_CTL, (was & ~0xffu) | (uint32_t)(uint8_t)(int8_t)v);
	if (ice_mic_level_lines++ < 64) {
		mic("icemic_level: TX0_VOL_CTL %#x -> %#x (TX_DEC0 Volume %d = %+d dB; %+d dB from the UCM level)\n", was,
		    mic_rd(txm, TXM_TX0_VOL_CTL), 84 + v, v, (int)ice_mic_level_db);
	}
}

/* the close: back end (q6apm_lpass_dai_shutdown) then stream (q6apm_dai_close), late answers, unmap, the window zeroed */
static bool
r2_close(void)
{
	uint8_t b[32];
	uint32_t n, w[11] = { 0 };              /* c2_dsp_unmap's packet */
	bool ok = true;

	if (r2.be_started) {
		n = au_mgmt(b, R2_BE_SG);
		ok &= r2_call(APM_CMD_GRAPH_STOP_, b, n, "GRAPH_STOP back end 0x4009");
	}
	if (r2.be_open) {
		n = au_mgmt(b, R2_BE_SG);
		ok &= r2_call(APM_CMD_GRAPH_CLOSE_, b, n, "GRAPH_CLOSE back end 0x4009");
	}
	if (r2.fe_started) {
		n = au_mgmt(b, R2_FE_SG);
		ok &= r2_call(APM_CMD_GRAPH_STOP_, b, n, "GRAPH_STOP stream 0x4003");
	}
	if (r2.fe_open) {
		n = au_mgmt(b, R2_FE_SG);
		ok &= r2_call(APM_CMD_GRAPH_CLOSE_, b, n, "GRAPH_CLOSE stream 0x4003");
	}
	if (r2.mapped) {
		int32_t s;

		sleep_ms(100);                  /* (the buffers that come back at the stop: the loop drops them) */
		w[0] = 0 | 6u << 4 | (uint32_t)sizeof(w) << 8;
		w[1] = GPR_DOMAIN_ADSP | GPR_DOMAIN_APPS << 8;
		w[2] = APM_IID;
		w[3] = APM_IID;
		w[4] = R2_FE_GRAPH_ID;
		w[5] = 0x0100100Du;
		w[6] = r2.handle;
		s = mic_ask(w, sizeof(w), w[5], 0xffffffffu, NULL);
		micok(s == 0, "r2: SHARED_MEM_UNMAP_REGIONS %#x: %s (status %#x)\n", r2.handle, s == 0 ? "OK" : "NOT DONE", s);
		ok &= s == 0;
		bzero((void *)(c2.buf + C2_BUF_SIZE), C2_MIC_SIZE);     /* nothing of the recording kept in memory */
		c2_clean(c2.buf + C2_BUF_SIZE, C2_MIC_SIZE);
	}
	return ok;
}

/*
 * 17r2c: tx_macro_component_probe's init, which 17r1c / 17r2b never made (Linux makes it once when the card binds, and
 * tx_macro_mclk_enable's regcache_sync writes it to the hardware again on every MCLK enable): TX0_TX_PATH_SEC7 [5:0] =
 * 0x0a (DEC0's register; reset value 0x25), CDC_TX_TOP_CSR_SWR_AMIC0_CTL / AMIC1_CTL = CDC_TX_SWR_MIC_CLK_DEFAULT 0
 * ("Enable swr mic0 and mic1 clock" -- the clock of the SoundWire AMIC inputs the SWR_MIC0 mux feeds DEC0 from).
 * Found values back at the end.
 */
#define TXM_SWR_AMIC0_CTL               0x0d0u
#define TXM_SWR_AMIC1_CTL               0x0d4u
#define TXM_TX0_PATH_SEC7               0x42cu
static struct {
	uint32_t sec7, amic0, amic1, va_mic[3];
	bool done, va_done;
} mp;

/*
 * 17r2d: va_macro_probe's init, also never made by our kits (17r2c: still no buffer). This DT's VA macro is
 * "qcom,kaanapali-lpass-va-macro", "qcom,sm8550-lpass-va-macro" -> sm8550_va_data: has_swr_master = true, so Linux
 * sets at probe "default CLK div to 1": CDC_VA_TOP_CSR_SWR_MIC_CTL0 / CTL1 / CTL2 (VA +0xd0 / +0xd4 / +0xd8)
 * [mask 0xee] = 0xcc (CDC_VA_SWR_MIC_CLK_SEL_0_1_DIV1; reset / regcache default 0xee), and regcache_sync_region writes
 * them again on every va_macro_mclk_enable (fsgen). They are the clock selects of the SoundWire mic inputs (two per
 * register: SWR_MIC0 / 1 in CTL0, the input DEC0 is muxed to); 0xee = both fields 0b111, the value no Linux path ever
 * leaves on this board. Found values back at the end. (va_macro_probe's VA SoundWire reset pulse is not made: this
 * board has no VA SoundWire master in use, and level E already runs the VA SWR clock.)
 */
static bool
mic_va_probe_init(const struct mic_blk *va)
{
	static const char *const nm[3] = { "VA SWR_MIC_CTL0 [0xee] = 0xcc DIV1 (va_macro_probe)",
		"VA SWR_MIC_CTL1 [0xee] = 0xcc DIV1 (va_macro_probe)", "VA SWR_MIC_CTL2 [0xee] = 0xcc DIV1 (va_macro_probe)" };
	bool ok = true;

	if (va == NULL || va->va == 0) {
		mic("r1c: the VA macro is not mapped: VA SWR_MIC_CTL0-2 NOT set (Linux sets them at probe)\n");
		return true;
	}
	for (uint32_t i = 0; i < 3; i++) {
		mp.va_mic[i] = mic_rd(va, 0xd0u + 4u * i);
	}
	mp.va_done = true;
	mic("r1c: vamacro (va_macro_probe init) found: SWR_MIC_CTL0 %#x, CTL1 %#x, CTL2 %#x, SWR_CTRL %#x\n", mp.va_mic[0],
	    mp.va_mic[1], mp.va_mic[2], mic_rd(va, 0xdc));
	for (uint32_t i = 0; i < 3; i++) {
		ok &= mic_upd(va, 0xd0u + 4u * i, nm[i], 0xee, 0xcc);
	}
	return ok;
}

static void
mic_va_probe_back(const struct mic_blk *va)
{
	if (!mp.va_done) {
		return;
	}
	for (uint32_t i = 3; i-- > 0;) {
		(void)mic_upd(va, 0xd0u + 4u * i, "VA SWR_MIC_CTLn back", 0xff, mp.va_mic[i]);
	}
	mp.va_done = false;
}

static bool
mic_txm_probe_init(const struct mic_blk *txm)
{
	bool ok = true;

	mp.sec7 = mic_rd(txm, TXM_TX0_PATH_SEC7);
	mp.amic0 = mic_rd(txm, TXM_SWR_AMIC0_CTL);
	mp.amic1 = mic_rd(txm, TXM_SWR_AMIC1_CTL);
	mp.done = true;
	mic("r1c: txmacro (component probe init) found: TX0_PATH_SEC7 %#x, SWR_AMIC0_CTL %#x, SWR_AMIC1_CTL %#x\n", mp.sec7,
	    mp.amic0, mp.amic1);
	ok &= mic_upd(txm, TXM_TX0_PATH_SEC7, "TX0_PATH_SEC7 [5:0] = 0x0a (tx_macro_component_probe)", 0x3f, 0x0a);
	ok &= mic_wr(txm, TXM_SWR_AMIC0_CTL, "SWR_AMIC0_CTL = 0 (swr mic0 clock, tx_macro_component_probe)", 0, 0xff);
	ok &= mic_wr(txm, TXM_SWR_AMIC1_CTL, "SWR_AMIC1_CTL = 0 (swr mic1 clock, tx_macro_component_probe)", 0, 0xff);
	return ok;
}

static void
mic_txm_probe_back(const struct mic_blk *txm)
{
	if (!mp.done) {
		return;
	}
	(void)mic_wr(txm, TXM_SWR_AMIC1_CTL, "SWR_AMIC1_CTL back", mp.amic1, 0xff);
	(void)mic_wr(txm, TXM_SWR_AMIC0_CTL, "SWR_AMIC0_CTL back", mp.amic0, 0xff);
	(void)mic_upd(txm, TXM_TX0_PATH_SEC7, "TX0_PATH_SEC7 back", 0xff, mp.sec7);
	mp.done = false;
}

/*
 * ---- The path in two halves (P123-96) ---------------------------------------------------------------------------------
 * The November test boots went up, held the path and went down in one function each (levels E and 17r1c); the same writes in
 * the same order, now up when macOS starts to record and down when it has stopped, more than once a boot. What differs the
 * second time: the supplies' votes and (icedsp_holdclk=1) the PRM votes are still there and are not asked again, and swr2's
 * start bit, which stays set once its frames ran (17q3), is our own.
 */
static const unsigned mic_lpi_pins[4] = { 0, 1, 2, 14 };
static const uint32_t mic_lpi_pull[4] = { 0, 2, 2, 2 };       /* clock: bias off; data: bus-hold (keeper) */
static const struct {
	uint32_t param, id, hz;
	const char *name;
} mic_vote_tab[3] = {
	{ PARAM_ID_RSC_HW_CORE, MIC_HW_LPASS, 0, "LPASS_HW_MACRO_VOTE (hw block 1)" },
	{ PARAM_ID_RSC_HW_CORE, MIC_HW_DCODEC, 0, "LPASS_HW_DCODEC_VOTE (hw block 2)" },
	{ PARAM_ID_RSC_AUDIO_HW_CLK, MIC_CLK_TX_CORE_MCLK, MIC_MCLK_HZ, "TX_CORE_MCLK 0x30c" },
};
static uint8_t mic_votes;               /* bit n: mic_vote_tab[n] granted and not given back */
static bool mic_ours;                   /* swr2 has been started here in this boot */

/* one recording's path, on its thread's stack: which parts were begun, and what their registers held before */
struct mic_path {
	struct mic_blk txm, va, swr, lpi;
	vm_offset_t tlmm161;
	uint32_t f161_ctl, f161_io, f_txm[4], f_va[4], f_lpi[4];
	uint32_t f_comp_cfg, f_ee, f_fifo_cfg, f_enum, f_frame, f_mcp_cfg, f_clk;
	int32_t f_ch1;
	uint32_t level;                 /* the input level written (mic_level_apply) */
	unsigned dev;                   /* the codec's number on the bus */
	uint64_t on_us;                 /* the decimator came on: the high-pass work is due 300 ms later */
	bool powered, clocks, pads, bus, codec, params, graphs, stream, dec;
};

/* steps 0 to 4 of the bus and 17r1b: power, votes, clocks, the master, the codec found and brought up; NULL or what failed */
static const char *
mic_bus_up(struct mic_path *p)
{
	struct mic_blk *txm = &p->txm, *va = &p->va, *swr = &p->swr, *lpi = &p->lpi;
	uint32_t version, slv, last_slv = 0xffffffffu, seen = 0, f_link;
	bool usable = true, frames = false;
	uint64_t t0;

	/* 0: the codec's reset pad (main TLMM, not a reserved range) and its supplies */
	p->tlmm161 = mic_map(MIC_TLMM161_PAGE, 0x4000);
	if (p->tlmm161 == 0) {
		return "the codec's reset pad cannot be mapped";
	}
	if ((rd(p->tlmm161 + 0x1004) & 1) && !mic_rails) {
		mic("power: the codec is already out of reset, and not by us: no vote, no pad write\n");
	} else {
		p->powered = mic_codec_power(p->tlmm161, &p->f161_ctl, &p->f161_io);
	}

	/* 1: the PRM votes */
	for (unsigned i = 0; i < 3; i++) {
		if (!(mic_votes & (1u << i)) && mic_prm(true, mic_vote_tab[i].param, mic_vote_tab[i].id, mic_vote_tab[i].hz,
		    mic_vote_tab[i].name) != 0) {
			return "a PRM vote was not granted";
		}
		mic_votes |= (uint8_t)(1u << i);
	}
	*txm = (struct mic_blk){ "txmacro", MIC_TXM_PHYS, mic_map(MIC_TXM_PHYS, 0x4000) };
	*va = (struct mic_blk){ "vamacro", MIC_VA_PHYS, mic_map(MIC_VA_PHYS, 0x4000) };
	*swr = (struct mic_blk){ "swr2", MIC_SWR_PHYS, mic_map(MIC_SWR_PHYS, 0x10000) };
	*lpi = (struct mic_blk){ "lpi_tlmm", MIC_LPI_PHYS, mic_map(MIC_LPI_PHYS, 0x10000) };
	if (txm->va == 0 || va->va == 0 || swr->va == 0 || lpi->va == 0) {
		return "the LPASS registers cannot be mapped";
	}

	/* 2: the VA macro's fsgen */
	p->f_va[0] = mic_rd(va, TXM_MCLK_CONTROL);
	p->f_va[1] = mic_rd(va, TXM_FS_CNT_CONTROL);
	p->f_va[2] = mic_rd(va, TXM_SWR_CONTROL);
	p->f_va[3] = mic_rd(va, TXM_TOP_CFG0);
	p->f_txm[0] = mic_rd(txm, TXM_MCLK_CONTROL);
	p->f_txm[1] = mic_rd(txm, TXM_FS_CNT_CONTROL);
	p->f_txm[2] = mic_rd(txm, TXM_SWR_CONTROL);
	p->f_txm[3] = mic_rd(txm, TXM_FREQ_MCLK);
	mic("vamacro found: MCLK_CONTROL %#x, FS_CNT_CONTROL %#x, SWR_CONTROL %#x, TOP_CFG0 %#x; txmacro: MCLK_CONTROL %#x, "
	    "FS_CNT_CONTROL %#x, SWR_CONTROL %#x, FREQ_MCLK %#x\n", p->f_va[0], p->f_va[1], p->f_va[2], p->f_va[3], p->f_txm[0],
	    p->f_txm[1], p->f_txm[2], p->f_txm[3]);
	p->clocks = true;
	(void)mic_upd(va, TXM_MCLK_CONTROL, "MCLK_CONTROL", 0x1, 0x1);
	(void)mic_wr(va, TXM_FS_CNT_CONTROL, "FS_CNT_CONTROL (enable + counter clear)", (p->f_va[1] & ~3u) | 3u, 0x1);
	(void)mic_upd(va, TXM_FS_CNT_CONTROL, "FS_CNT_CONTROL (clear off)", 0x3, 0x1);
	(void)mic_upd(va, TXM_TOP_CFG0, "TOP_CFG0 FS_BROADCAST_EN", 0x2, 0x2);
	(void)mic_upd(va, TXM_SWR_CONTROL, "SWR_CONTROL clock", 0x1, 0x1);

	/* 3: the TX macro (probe, then swr2's iface clock) */
	(void)mic_upd(txm, TXM_SWR_CONTROL, "SWR_CONTROL reset on (probe)", 0x2, 0x2);
	(void)mic_upd(txm, TXM_SWR_CONTROL, "SWR_CONTROL clock on (probe)", 0x1, 0x1);
	(void)mic_upd(txm, TXM_SWR_CONTROL, "SWR_CONTROL reset off (probe)", 0x2, 0x0);
	/* (17q3 / 17r1a: bit 0 always reads back 0 -- write-only here; the bus ran regardless: not checked) */
	(void)mic_wr(txm, TXM_FREQ_MCLK, "FREQ_MCLK bit 0 (swclk gate, write-only)", p->f_txm[3] | 1u, 0);
	(void)mic_upd(txm, TXM_MCLK_CONTROL, "MCLK_CONTROL enable (swclk gate)", 0x1, 0x1);
	(void)mic_upd(txm, TXM_FS_CNT_CONTROL, "FS_CNT_CONTROL enable (swclk gate)", 0x1, 0x1);
	(void)mic_upd(txm, TXM_SWR_CONTROL, "SWR_CONTROL clock on (swclk gate)", 0x1, 0x1);
	if (!(mic_rd(txm, TXM_MCLK_CONTROL) & 1) || (mic_rd(txm, TXM_SWR_CONTROL) & 3) != 1) {
		return "the TX macro's clocks did not come on";
	}

	/* 4: swr2: one version read; the rest only if it is v2.x and nobody else's */
	version = mic_rd(swr, SWR_HW_VERSION);
	if ((version >> 24) != 2) {
		return "swr2 is not a v2.x master";
	}
	p->f_comp_cfg = mic_rd(swr, SWR_COMP_CFG);
	p->f_ee = mic_rd(swr, SWR_LINK_MANAGER_EE);
	p->f_fifo_cfg = mic_rd(swr, SWR_CMD_FIFO_CFG);
	p->f_enum = mic_rd(swr, SWR_ENUMERATOR_CFG);
	p->f_frame = mic_rd(swr, SWR_FRAME_CTRL_BANK0);
	p->f_mcp_cfg = mic_rd(swr, SWR_MCP_CFG);
	p->f_clk = mic_rd(swr, SWR_CLK_CTRL);
	f_link = mic_rd(swr, SWR_LINK_STATUS);
	mic("swr2 %#x found: COMP_CFG %#x, LINK_MANAGER_EE %#x, COMP_PARAMS %#x, CMD_FIFO_CFG %#x, ENUMERATOR_CFG %#x, "
	    "FRAME_CTRL_BANK0 %#x, MCP_CFG %#x, MCP_STATUS %#x, MCP_SLV_STATUS %#x, INT_STATUS %#x, INT_CPU_EN %#x (left: "
	    "no handler here, polled), CLK_CTRL %#x, LINK_STATUS %#x\n", version, p->f_comp_cfg, p->f_ee,
	    mic_rd(swr, SWR_COMP_PARAMS), p->f_fifo_cfg, p->f_enum, p->f_frame, p->f_mcp_cfg, mic_rd(swr, SWR_MCP_STATUS),
	    mic_rd(swr, SWR_MCP_SLV_STATUS), mic_rd(swr, SWR_INT_STATUS), mic_rd(swr, SWR_INT_CPU_EN), p->f_clk, f_link);
	if (!mic_ours && ((p->f_comp_cfg & 1) || (f_link & 1) || (p->f_clk & 1))) {
		return "swr2 runs already, and not by us";
	}
	for (unsigned i = 0; i < 4; i++) {
		p->f_lpi[i] = mrd(lpi->va + 0x1000UL * mic_lpi_pins[i]);
		usable &= ((p->f_lpi[i] >> 2) & 0xf) <= 1;
	}
	mic("lpi_tlmm found: gpio0 %#x, gpio1 %#x, gpio2 %#x, gpio14 %#x%s\n", p->f_lpi[0], p->f_lpi[1], p->f_lpi[2], p->f_lpi[3],
	    usable ? "" : ": a pad has another function: pads LEFT ALONE");
	p->pads = usable;
	for (unsigned i = 0; i < 4 && usable; i++) {
		char reg[40];

		/* set_mux: function 1 (swr_tx_*); config_set: pull, 2 mA (0), OE 0; slew 1 at bit 11 (same register) */
		snprintf(reg, sizeof(reg), "gpio%u CFG -> swr_tx_%s", mic_lpi_pins[i], i == 0 ? "clk" : "data");
		(void)mic_wr(lpi, 0x1000u * mic_lpi_pins[i], reg, (p->f_lpi[i] & ~(0x3ffu | 3u << 11)) | mic_lpi_pull[i] | 1u << 2 |
		    1u << 11, 0x3ffu | 3u << 11);
	}
	/* qcom_swrm_init, v2 (no audio_cgcr reset in the DT; no interrupt mask register on v2) */
	p->bus = mic_ours = true;
	(void)mic_wr(swr, SWR_FRAME_CTRL_BANK0, "MCP_FRAME_CTRL_BANK(0) rows 50 (index 1) cols 16 (index 7)", 1u << 3 | 7u, 0xff);
	(void)mic_wr(swr, SWR_ENUMERATOR_CFG, "ENUMERATOR_CFG auto enumeration", 1, 0x1);
	(void)mic_wr(swr, SWR_MCP_CFG, "MCP_CFG max no-ping commands 0x1f", (p->f_mcp_cfg & ~(0x1fu << 17)) | 0x1fu << 17,
	    0x1fu << 17);
	(void)mic_wr(swr, SWR_LINK_MANAGER_EE, "LINK_MANAGER_EE = CPU", 1, 0x3);
	(void)mic_wr(swr, SWR_CLK_CTRL, "V2 CLK_CTRL clock start", 1, 0x1);
	(void)mic_wr(swr, SWR_CMD_FIFO_CFG, "CMD_FIFO_CFG 7 retries | continue on ignore", 7u | 1u << 31, 0x80000007u);
	(void)mic_wr(swr, SWR_COMP_CFG, "COMP_CFG enable", 1, 0x3);
	(void)mic_wr(swr, SWR_COMP_CFG, "COMP_CFG irq pulse", 2, 0x3);
	(void)mic_wr(swr, SWR_INT_CLEAR, "INTERRUPT_CLEAR all", 0xffffffffu, 0);
	(void)mic_wr(swr, SWR_COMP_CFG, "COMP_CFG irq pulse | enable", 3, 0x3);
	for (unsigned i = 0; i <= 100 && !frames; i++) {        /* swrm_wait_for_frame_gen_enabled: 100 x 0.5 ms */
		frames = mic_rd(swr, SWR_LINK_STATUS) & 1;
		if (!frames) {
			delay_for_interval(500, NSEC_PER_USEC);
		}
	}
	if (!frames) {
		return "the SoundWire bus did not start";
	}

	/* the enumeration: auto enumeration assigns device numbers; the attached devices' ids are read */
	t0 = now_us();
	while (now_us() - t0 < 500000ull && !mic_dead() && (p->dev == 0 || now_us() - t0 <= 100000ull)) {
		slv = mic_rd(swr, SWR_MCP_SLV_STATUS);
		if (slv != last_slv) {
			mic("swr2 MCP_SLV_STATUS %#x at %llu ms (INT_STATUS %#x)\n", slv, (now_us() - t0) / 1000,
			    mic_rd(swr, SWR_INT_STATUS));
			last_slv = slv;
		}
		for (unsigned m = 1; m <= 11; m++) {
			uint32_t id1, id2, mfg, part, uniq;

			if (((slv >> (2 * m)) & 3) == 0 || (seen & (1u << m))) {
				continue;
			}
			seen |= 1u << m;
			/* (sdw_extract_slave_id: DEV_ID_1 = the address's bytes 2, 3, 4, 5 from the top, DEV_ID_2 = 1, 0) */
			id1 = mic_rd(swr, SWR_DEV_ID_1(m));
			id2 = mic_rd(swr, SWR_DEV_ID_2(m));
			uniq = id1 & 0xf;
			mfg = ((id1 >> 8) & 0xff) << 8 | ((id1 >> 16) & 0xff);
			part = ((id1 >> 24) & 0xff) << 8 | (id2 & 0xff);
			if (mfg == WCD_SDW_MFG && part == WCD_SDW_PART && uniq == WCD_SDW_TX_UNIQUE) {
				p->dev = m;
			}
			mic("swr2 device %u: DEV_ID_1 %#x DEV_ID_2 %#x -> unique %u, manufacturer %#06x, part %#06x%s\n", m, id1,
			    id2, uniq, mfg, part, p->dev == m ? ": THE WCD9395 TX DEVICE (sdw20217010e00 unique 3)" : "");
		}
		sleep_ms(2);
	}
	if (p->dev == 0) {
		return "the codec did not answer on its bus";
	}
	if (!mic_cmd_reads(swr, p->dev)) {
		return "the codec's registers cannot be read";
	}
	mic_tag = "r1b";
	p->codec = true;
	return mic_cdc_up(swr, p->dev) && mic_cdc_bad == 0 ? NULL : "a register of the codec did not take its value";
}

/* 17r1c with 17r2 in Linux's order (see the comments above mic_sdw_w and r2): NULL, or what failed */
static const char *
mic_path_up(struct mic_path *p)
{
	const struct mic_blk *txm = &p->txm, *swr = &p->swr;
	const unsigned bad0 = mic_bad, dev = p->dev;
	bool ok;

	mic_tag = "r1c";
	if (((mic_rd(swr, SWR_COMP_PARAMS) >> 5) & 0x1f) < MIC_M_PORT) {
		return "swr2 has no port 2";
	}
	bzero(&mr, sizeof(mr));
	mr.curr = mr.start = mic_rd(swr, SWR_MCP_STATUS) & 1;
	for (uint32_t b = 0; b < 2; b++) {
		mr.f_pc[b] = mic_rd(swr, SWR_DP_PORT_CTRL(MIC_M_PORT, b));
		mr.f_pc2[b] = mic_rd(swr, SWR_DP_PORT_CTRL_2(MIC_M_PORT, b));
		mr.f_hc[b] = mic_rd(swr, SWR_DP_HCTRL(MIC_M_PORT, b));
		mr.f_frame[b] = mic_rd(swr, SWR_FRAME_CTRL_BANK(b));
	}
	mr.f_bc1 = mic_rd(swr, SWR_DP_BLOCK_CTRL_1_NUM0);
	mic("r1c: swr2 found: bank %u, DP2 PORT_CTRL %#x / %#x, PORT_CTRL_2 %#x / %#x, HCTRL %#x / %#x, 0x102c %#x, "
	    "FRAME_CTRL_BANK %#x / %#x, INT_STATUS %#x\n", mr.curr, mr.f_pc[0], mr.f_pc[1], mr.f_pc2[0], mr.f_pc2[1], mr.f_hc[0],
	    mr.f_hc[1], mr.f_bc1, mr.f_frame[0], mr.f_frame[1], mic_rd(swr, SWR_INT_STATUS));
	p->f_ch1 = mic_cmd_read(swr, dev, 0x300e);
	if (p->f_ch1 < 0) {
		return "the codec's gain register cannot be read";
	}
	/* the TX macro's component-probe init (card bind), the mixer control (a), the TX macro's kcontrols + hw_params (b) */
	p->params = true;
	ok = mic_va_probe_init(&p->va);
	ok &= mic_txm_probe_init(txm);
	mic_gain_log(swr, txm, dev, "found");
	ok &= mic_cdc_field(swr, dev, 0x300e, "ANA_TX_CH1 ADC1 Volume = 14 (+21.0 dB)", 0x1f, MIC_ADCVOL);
	ok &= mic_dec_mux(txm);
	if (!ok || mic_cdc_bad != 0 || mic_bad != bad0) {
		return "a register did not take its value";
	}
	/* startup: map + both GRAPH_OPENs (pcm_new / q6apm_lpass_dai_startup / q6apm_dai_open: before prepare) */
	p->graphs = true;
	if (!r2_startup()) {
		return "the DSP did not open the recording's graphs";
	}
	/* c: the BE link's prepare: qcom_snd_sdw_prepare (sdw_prepare_stream + sdw_enable_stream), then q6apm_lpass_dai_prepare */
	p->stream = true;
	if (!mic_swr_up(swr, dev)) {
		return "the SoundWire stream did not come up";
	}
	if (!r2_be_prepare()) {
		return "the DSP did not take the recording's format";
	}
	/* d: the DAPM stream event (decimator, then the codec's ADC1_MIXER tx_swr_ctrl), the input level, then mute_stream(0) */
	p->dec = true;
	ok = mic_dec_up(txm, &p->va);
	ok &= mic_cdc_field(swr, dev, 0x3405, "SWR_TX_CLK_RATE current bank 9.6 MHz (tx_swr_ctrl)", mr.curr ? 0xf0 : 0x0f, 0);
	ok &= mic_cdc_field(swr, dev, 0x3405, "SWR_TX_CLK_RATE other bank 9.6 MHz (tx_swr_ctrl)", mr.curr ? 0x0f : 0xf0, 0);
	mic_level_apply(txm, &p->level);
	ok &= mic_upd(txm, TXM_TX0_PATH_CTL, "TX0_PATH_CTL PGA_MUTE 0 (tx_macro_digital_mute 0)", 0x10, 0);
	mic_gain_log(swr, txm, dev, "as written (decimator running, unmuted)");
	p->on_us = now_us();
	if (!ok || mic_cdc_bad != 0 || mic_bad != bad0 || mr.switch_bad != 0) {
		return "a register did not take its value";
	}
	/* the front end's prepare + trigger START; the loop takes the buffers from here on (mic_take) */
	mic_last_us = now_us();
	__atomic_store_n(&msv_live, 1, __ATOMIC_RELEASE);
	return r2_fe_start() ? NULL : "the DSP did not start the recording";
}

/* everything back in reverse, each part only if it was begun; false: something did not go back as wanted */
static bool
mic_path_down(struct mic_path *p)
{
	const struct mic_blk *txm = &p->txm, *va = &p->va, *swr = &p->swr, *lpi = &p->lpi;
	const unsigned dev = p->dev, bad0 = mic_bad + mic_cdc_bad;
	bool ok = true, held;
	char n[48];

	if (p->graphs) {
		ok &= r2_close();
	}
	if (mic_dead()) {
		mic_votes = 0;
		ok = false;
		goto unmap;
	}
	if (p->dec) {
		(void)mic_upd(txm, TXM_TX0_PATH_CTL, "TX0_PATH_CTL PGA_MUTE 1 (tx_macro_digital_mute 1)", 0x10, 0x10);
	}
	if (p->stream) {
		ok &= mic_swr_down(swr, dev);
	}
	if (p->dec) {
		(void)mic_cdc_field(swr, dev, 0x3405, "SWR_TX_CLK_RATE other bank (tx_swr_ctrl POST_PMD)", mr.curr ? 0x0f :
		    0xf0, 0);
		(void)mic_cdc_field(swr, dev, 0x3405, "SWR_TX_CLK_RATE current bank (tx_swr_ctrl POST_PMD)", mr.curr ? 0xf0 :
		    0x0f, 0);
	}
	if (p->params) {
		mic_dec_down(txm, p->dec);
		mic_txm_probe_back(txm);
		mic_va_probe_back(va);
		(void)mic_cdc_field(swr, dev, 0x300e, "ANA_TX_CH1 ADC1 Volume back", 0x1f, (uint8_t)(p->f_ch1 & 0x1f));
	}
	if (p->stream) {
		for (uint32_t b = 0; b < 2; b++) {
			snprintf(n, sizeof(n), "DP2 PORT_CTRL_BANK(%u) back", b);
			(void)mic_wr(swr, SWR_DP_PORT_CTRL(MIC_M_PORT, b), n, mr.f_pc[b], 0xffffffffu);
			snprintf(n, sizeof(n), "DP2 PORT_CTRL_2_BANK(%u) back", b);
			(void)mic_wr(swr, SWR_DP_PORT_CTRL_2(MIC_M_PORT, b), n, mr.f_pc2[b], 0xff);
			snprintf(n, sizeof(n), "DP2 PORT_HCTRL_BANK(%u) back", b);
			(void)mic_wr(swr, SWR_DP_HCTRL(MIC_M_PORT, b), n, mr.f_hc[b], 0xff);
		}
		(void)mic_wr(swr, SWR_DP_BLOCK_CTRL_1_NUM0, "0x102c back", mr.f_bc1, 0);
		if (mr.curr == mr.start) {
			snprintf(n, sizeof(n), "MCP_FRAME_CTRL_BANK(%u) back (the idle bank)", mr.start ^ 1u);
			(void)mic_wr(swr, SWR_FRAME_CTRL_BANK(mr.start ^ 1u), n, mr.f_frame[mr.start ^ 1u], 0xff);
		} else {
			mic("r1c: the bus ended in bank %u, not %u: MCP_FRAME_CTRL_BANK left as the switches set them\n", mr.curr,
			    mr.start);
		}
	}
	if (p->codec) {
		mic_tag = "r1b";
		mic_cdc_down(swr, dev);
	}
	/* 5: swr2 first (while its clock still runs), then the pads, the TX macro, the VA macro */
	if (p->bus) {
		(void)mic_wr(swr, SWR_COMP_CFG, "COMP_CFG back", p->f_comp_cfg, 0x3);
		(void)mic_wr(swr, SWR_INT_CLEAR, "INTERRUPT_CLEAR all", 0xffffffffu, 0);
		(void)mic_wr(swr, SWR_CMD_FIFO_CFG, "CMD_FIFO_CFG back", p->f_fifo_cfg, 0x80000007u);
		/* (CLK_START stays 1 once the frames run -- 17q3 / 17r1a; Linux never clears it; the TX macro's clock gate
		 * and the MCLK release below stop the bus: not checked) */
		(void)mic_wr(swr, SWR_CLK_CTRL, "V2 CLK_CTRL back (sticky start bit)", p->f_clk, 0);
		(void)mic_wr(swr, SWR_LINK_MANAGER_EE, "LINK_MANAGER_EE back", p->f_ee, 0x3);
		(void)mic_wr(swr, SWR_MCP_CFG, "MCP_CFG back", p->f_mcp_cfg, 0x1fu << 17);
		(void)mic_wr(swr, SWR_ENUMERATOR_CFG, "ENUMERATOR_CFG back", p->f_enum, 0x1);
		(void)mic_wr(swr, SWR_FRAME_CTRL_BANK0, "MCP_FRAME_CTRL_BANK(0) back", p->f_frame, 0xff);
	}
	for (unsigned i = 4; i-- > 0 && p->pads;) {
		snprintf(n, sizeof(n), "gpio%u CFG back", mic_lpi_pins[i]);
		(void)mic_wr(lpi, 0x1000u * mic_lpi_pins[i], n, p->f_lpi[i], 0x3ffu | 3u << 11);
	}
	if (p->clocks) {
		(void)mic_wr(txm, TXM_SWR_CONTROL, "SWR_CONTROL back", p->f_txm[2], 0x3);
		(void)mic_wr(txm, TXM_FS_CNT_CONTROL, "FS_CNT_CONTROL back", p->f_txm[1], 0x1);
		(void)mic_wr(txm, TXM_MCLK_CONTROL, "MCLK_CONTROL back", p->f_txm[0], 0x1);
		(void)mic_wr(txm, TXM_FREQ_MCLK, "FREQ_MCLK back", p->f_txm[3], 0x1);
		(void)mic_wr(va, TXM_SWR_CONTROL, "SWR_CONTROL back", p->f_va[2], 0x3);
		(void)mic_wr(va, TXM_MCLK_CONTROL, "MCLK_CONTROL back", p->f_va[0], 0x1);
		(void)mic_wr(va, TXM_FS_CNT_CONTROL, "FS_CNT_CONTROL back", p->f_va[1], 0x1);
		(void)mic_wr(va, TXM_TOP_CFG0, "TOP_CFG0 back", p->f_va[3], 0x2);
	}
	ok &= mic_bad + mic_cdc_bad == bad0;
unmap:
	if (txm->va != 0) {
		ml_io_unmap(txm->va, 0x4000);
	}
	if (va->va != 0) {
		ml_io_unmap(va->va, 0x4000);
	}
	if (swr->va != 0) {
		ml_io_unmap(swr->va, 0x10000);
	}
	if (lpi->va != 0) {
		ml_io_unmap(lpi->va, 0x10000);
	}
	/* the codec's reset pad back as found (the bus is already put back): CTL first (OE back), then IO */
	if (p->powered) {
		wr(p->tlmm161 + 0x1000, p->f161_ctl);
		settle();
		wr(p->tlmm161 + 0x1004, p->f161_io & 2);
		settle();
		mic("power: gpio161 back: ctl %#x io %#x (the codec held in reset again); the RPMh votes for L15B / BOB1 / L1G "
		    "stay\n", rd(p->tlmm161 + 0x1000), rd(p->tlmm161 + 0x1004));
		ok &= rd(p->tlmm161 + 0x1000) == p->f161_ctl;
	}
	if (p->tlmm161 != 0) {
		ml_io_unmap(p->tlmm161, 0x4000);
	}
	/*
	 * No LPASS register is read from here on. KIT3 G1: with icedsp_holdclk=1 the votes stay (yzddmr6 CapturePipeline.cpp:73
	 * closeClocks: CapturePRMHeldForIsland), for the next recording; also after one that failed: beside the speakers nothing is
	 * released that could send the DSP into its LLCC island (SCID 12, which nobody sets up here: it crashes).
	 */
	held = dsp_holdclk();
	for (unsigned i = 3; i-- > 0 && !held;) {
		if (mic_votes & (1u << i)) {
			ok &= mic_prm(false, mic_vote_tab[i].param, mic_vote_tab[i].id, 0, mic_vote_tab[i].name) == 0;
			mic_votes &= (uint8_t)~(1u << i);
		}
	}
	return ok;
}

/*
 * ---- P123-60: sound down before the system sleeps, up after it (for the sleep driver: hakios_iceland_adsp.h) ----------------
 * The request is a word that the sound service's loop looks at in each pass (snd_parked) and that keeps a new start of the service
 * away. snd_in: that service is there, from before its first step to after its last. It is set first and the request looked at then,
 * the driver does it the other way round, so one of the two always sees the other.
 */
enum { PARK_NO, PARK_ASKED, PARKED };
static uint32_t snd_park, snd_in;

static bool
snd_enter(void)
{
	__atomic_store_n(&snd_in, 1, __ATOMIC_SEQ_CST);
	if (__atomic_load_n(&snd_park, __ATOMIC_SEQ_CST) == PARK_NO) {
		return true;
	}
	__atomic_store_n(&snd_in, 0, __ATOMIC_SEQ_CST);
	return false;
}

int
hakios_iceland_snd_down(void)
{
	const uint64_t t0 = now_us();
	uint32_t s = PARK_NO;

	(void)__atomic_compare_exchange_n(&snd_park, &s, PARK_ASKED, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
	hakios_iceland_ipcc_dsp_kick();
	while (__atomic_load_n(&snd_in, __ATOMIC_SEQ_CST) != 0 && __atomic_load_n(&snd_park, __ATOMIC_ACQUIRE) != PARKED) {
		if (now_us() - t0 > 6000000ull) {
			hakios_iceland_snd_up();
			return ETIMEDOUT;
		}
		sleep_ms(1);
	}
	return 0;
}

void
hakios_iceland_snd_up(void)
{
	__atomic_store_n(&snd_park, PARK_NO, __ATOMIC_SEQ_CST);
	hakios_iceland_ipcc_dsp_kick();
}

/* levels 7-11: attach, listen `seconds`, (8) answer and open, (9) QRTR, (10) GPR, (11) SNS; then the summary */
static bool
glink_listen(uint32_t level, uint32_t seconds)
{
	uint64_t t0 = now_us(), hello_wait = 0, gpr_at = 0;
	char list[600];
	int n = 0;
	struct gchan *ipcrtr = NULL, *apps = NULL;
	uint32_t gpr_step = 0, prm_wanted = 1, sns_step = 0, rate_hz = 10, audio_wanted = 0, smmu_wanted = 0, tone_wanted = 0;
	uint32_t sns_stream_s = 5, lux_wanted = 0;
	bool audio_done = false, smmu_done = false;
	uint64_t sns_at = 0, snd_next = 0;      /* snd_next: P123-95, the sound service's next start after a failure (0: none) */
	bool ok;

	PE_parse_boot_argn("icelux", &lux_wanted, sizeof(lux_wanted));             /* the light sensor too (kern.icelux) */
	PE_parse_boot_argn("iceaudio", &audio_wanted, sizeof(audio_wanted));
	PE_parse_boot_argn("icesmmu", &smmu_wanted, sizeof(smmu_wanted));
	/*
	 * laneD: the installed line lost icetone=1 in install-6.2 (room), so since then the speakers' sound service (icesnd=1
	 * runs only inside level D) never starts: the DSP is stopped after the 30 s look + 15 s hold, and IcelandAudio's
	 * "Speaker" plays into nothing (i65u console: no "snd: SERVICE UP", "stopping after the hold" at 167 s). iceld=<ids>
	 * holding '4' gives icetone its install-5 value 1; icetone= on the line still wins.
	 */
	if (!PE_parse_boot_argn("icetone", &tone_wanted, sizeof(tone_wanted))) {
		tone_wanted = PE_iceland_laned('4') ? 1 : 0;
	}
	/* laneD: the share (iceadsp_share=1) wants IPCRTR and FastRPC's intents as the service's own life does */
	if (svc_shared()) {
		g_wanted[0].intents = 20;
		g_wanted[3].intents = 4;
		say("service: SHARED: the kit's GLINK stays up until the run's end (not %u s)\n", seconds);
	}
	g_level = level;
	mark(M_GLINK, MARK_BUSY);
	if (!g_attach()) {
		mark(M_GLINK, MARK_FAIL);
		return false;
	}
	if (level >= 9) {
		mark(M_QRTR, MARK_BUSY);
	}
	while ((now_us() - t0 < seconds * 1000000ull || svc_shared()) && !g_broken && !adsp_stop_req) {
		g_pump();
		if (level >= 9 && !q_hello_sent) {
			if (ipcrtr == NULL) {
				for (unsigned i = 0; i < g_nchan; i++) {
					if (strcmp(g_chan[i].name, "IPCRTR") == 0 && g_chan[i].offered && !g_chan[i].closed) {
						ipcrtr = &g_chan[i];
						hello_wait = now_us();
					}
				}
			}
			/* (as qrtr_hello_work: ours goes out at once; the DSP's node, if its HELLO came first) */
			if (ipcrtr != NULL && (q_hello_heard || now_us() - hello_wait > 200000ull)) {
				if (!qrtr_hello(ipcrtr)) {
					q_hello_sent = true;    /* (tried once) */
				}
			}
		}
		/* level 10: APM state (asked again after 1 s), then PRM; steps 0 ask, 1/2 wait, 4 PRM, 5 wait, 9 done */
		if (level >= 10 && gpr_step != 9) {
			if (apps == NULL) {
				for (unsigned i = 0; i < g_nchan; i++) {
					bool known = false;

					for (unsigned r = 0; r < G_REMOTE_INTENTS; r++) {
						known |= g_chan[i].ri[r].there;
					}
					if (strcmp(g_chan[i].name, "adsp_apps") == 0 && g_chan[i].offered && !g_chan[i].closed && known) {
						apps = &g_chan[i];
					}
				}
			}
			if (apps != NULL) {
				uint64_t since = now_us() - gpr_at;

				if (gpr_step == 0) {
					mark(M_GPR, MARK_BUSY);
					gpr_step = gpr_apm_query(apps) ? 1 : 9;
					gpr_at = now_us();
				} else if ((gpr_step == 1 || gpr_step == 2) && gpr_apm_answers != 0) {
					gpr_step = 4;
				} else if (gpr_step == 1 && since > 1000000ull) {
					say("GPR: no answer from the APM in 1 s: asked again (the first is often lost)\n");
					gpr_step = gpr_apm_query(apps) ? 2 : 9;
					gpr_at = now_us();
				} else if (gpr_step == 2 && since > 2000000ull) {
					say("GPR: no answer from the APM to the second query either\n");
					gpr_step = 9;
				} else if (gpr_step == 4) {
					gpr_step = prm_wanted && gpr_prm_query(apps) ? 5 : 9;
					gpr_at = now_us();
				} else if (gpr_step == 5 && (gpr_prm_answers != 0 || since > 1500000ull)) {
					gpr_step = 9;
				}
			}
		}
		/* laneD: the share's clients, once GPR is settled (before the sound service, which then polls them itself) */
		if (level >= 9 && gpr_step == 9 && svc_shared()) {
			svc_shared_poll(ipcrtr);
		}
		/*
		 * icetone=1/2 (audio level D, OFF by default): only together with iceaudio=1 and icesmmu=1 (C2, the owner's
		 * yes) -- audio_tone refuses otherwise; it runs C2's setup, C1's back end and the tone in one go
		 */
		if (tone_wanted && (!audio_done || (snd_next != 0 && now_us() >= snd_next)) && level >= 10 && gpr_step == 9 &&
		    gpr_apm_answers && gpr_apm_state != 0 && apps != NULL && snd_enter()) {
			uint64_t began = now_us();

			audio_done = smmu_done = true;
			(void)audio_tone(apps, tone_wanted, audio_wanted, smmu_wanted);
			snd_next = snd_again(began);    /* P123-95: a failed sound service (icesnd=1) starts again after a pause */
			__atomic_store_n(&snd_in, 0, __ATOMIC_SEQ_CST);
		}
		/* iceaudio=1 (audio level C1): once the APM has said it is ready */
		if (audio_wanted && !audio_done && level >= 10 && gpr_step == 9 && gpr_apm_answers && gpr_apm_state != 0 &&
		    apps != NULL) {
			audio_done = true;
			(void)audio_c1(apps, 0, NULL);
		}
		/* icesmmu=1 (audio level C2, OFF by default: only with the owner's yes) */
		if (smmu_wanted == 1 && !smmu_done && (!audio_wanted || audio_done) && level >= 10 && gpr_step == 9 &&
		    gpr_apm_answers && gpr_apm_state != 0 && apps != NULL) {
			smmu_done = true;
			(void)audio_c2(apps);
		}
		/* level 11: SNS (steps 0 find the service, 1/2 SUIDs, 3 samples, 4 disabled, 5 done) */
		if (level >= 11 && sns_step != 5) {
			uint64_t since = now_us() - sns_at;

			if (q_resume_due != 0) {
				q_resume_due = 0;
				qrtr_resume(q_resume_node, q_resume_port);
			}
			if (sns_step == 0 && ipcrtr != NULL && q_hello_sent) {
				for (unsigned i = 0; i < q_nsrv; i++) {
					if (q_srv[i].service == SSC_QMI_SERVICE && !q_srv[i].gone) {
						s_ch = ipcrtr;
						s_port = q_srv[i].port;
					}
				}
				if (s_ch != NULL) {
					mark(M_SNS, MARK_BUSY);
					say("SNS: the sensors' client service at node %u port %u; our port %#x\n", q_remote, s_port,
					    QRTR_OUR_PORT);
					sns_step = ssc_suid("accel") ? 1 : 5;
					sns_at = now_us();
				}
			} else if (sns_step == 1 && (s_suids >= 1 || since > 2000000ull)) {
				sns_step = ssc_suid("ambient_light") ? 2 : 5;
				sns_at = now_us();
			} else if (sns_step == 2 && (s_suids >= 2 || since > 2000000ull)) {
				bool accel_on = false;

				if (s_accel) {
					uint8_t m[5] = { 0x0d };
					uint32_t r = rate_hz, e = 31 - (uint32_t)__builtin_clz(r), bits;

					bits = (127 + e) << 23 | ((e <= 23 ? r << (23 - e) : r >> (e - 23)) & 0x7fffff);
					pb_fixed(m + 1, bits, 4);
					accel_on = ssc_request(s_accel_low, s_accel_high, SSC_REQ_ENABLE, m, 5, "accel enable");
				} else {
					say("SNS: no accelerometer found: %s\n", lux_wanted ? "not enabled" : "nothing enabled");
				}
				/* icelux=1: the light sensor too, reporting on change (no body); kern.icelux follows its samples */
				if (lux_wanted && s_light) {
					s_light_on = ssc_request(s_light_low, s_light_high, SSC_REQ_ON_CHANGE, NULL, 0,
					    "light enable (on change)");
				} else if (lux_wanted) {
					say("SNS: no ambient light sensor found: not enabled\n");
				}
				sns_step = accel_on || s_light_on ? 3 : 5;
				sns_at = now_us();
			} else if (sns_step == 3 && since > (uint64_t)sns_stream_s * 1000000ull) {   /* 28a: 5 s of samples */
				if (s_accel) {
					(void)ssc_request(s_accel_low, s_accel_high, SSC_REQ_DISABLE, NULL, 0, "accel disable");
				}
				if (s_light_on) {
					(void)ssc_request(s_light_low, s_light_high, SSC_REQ_DISABLE, NULL, 0, "light disable");
					s_light_on = false;
				}
				sns_step = 4;
				sns_at = now_us();
			} else if (sns_step == 4 && since > 500000ull) {
				/* af_qrtr.c qrtr_port_remove: DEL_CLIENT for our port, to the control port */
				uint32_t pkt[5] = { QRTR_TYPE_DEL_CLIENT, QRTR_OUR_NODE, QRTR_OUR_PORT, 0, 0 };

				(void)qrtr_send(QRTR_TYPE_DEL_CLIENT, QRTR_OUR_PORT, q_remote, QRTR_PORT_CTRL, pkt, sizeof(pkt));
				say("SNS > DEL_CLIENT for our port %#x\n", QRTR_OUR_PORT);
				sns_step = 5;
			}
		}
		/*
		 * DSP1 (icedsp_irq=1): once every step above has settled (HELLO out, GPR asked, the sound service / FastRPC /
		 * SNS turns over), the pass waits for the DSP's doorbell (or the safety timeout) instead of 2 ms; else as before
		 */
		hakios_iceland_ipcc_dsp_wait(2, (level < 9 || q_hello_sent) && (level < 10 || gpr_step == 9) &&
		    (!tone_wanted || audio_done) && (!audio_wanted || audio_done) && (smmu_wanted != 1 || smmu_done) &&
		    (level < 11 || sns_step == 5) && q_resume_due == 0, dsp_glink_waiting);
	}
	/*
	 * The run ends (adsp_stop_req) while the sensors stream: their client stops first, as at the end of the stream's 5 s --
	 * accel and light disabled, DEL_CLIENT for our port -- with 500 ms at most for the DSP's answers; then GLINK closes
	 * below, and the caller stops the DSP.
	 */
	if (adsp_stop_req && level >= 11 && (sns_step == 3 || sns_step == 4)) {
		uint32_t pkt[5] = { QRTR_TYPE_DEL_CLIENT, QRTR_OUR_NODE, QRTR_OUR_PORT, 0, 0 };
		uint64_t t1 = now_us();

		say("stop: the run ends: the sensors' client stops first (500 ms at most)\n");
		if (sns_step == 3 && s_accel) {
			(void)ssc_request(s_accel_low, s_accel_high, SSC_REQ_DISABLE, NULL, 0, "accel disable");
		}
		if (sns_step == 3 && s_light_on) {
			(void)ssc_request(s_light_low, s_light_high, SSC_REQ_DISABLE, NULL, 0, "light disable");
			s_light_on = false;
		}
		(void)qrtr_send(QRTR_TYPE_DEL_CLIENT, QRTR_OUR_PORT, q_remote, QRTR_PORT_CTRL, pkt, sizeof(pkt));
		say("SNS > DEL_CLIENT for our port %#x\n", QRTR_OUR_PORT);
		sns_step = 5;
		while (now_us() - t1 < 500000ull && !g_broken) {
			g_pump();
			sleep_ms(2);
		}
		dsp_fwatch_look("kit sensors off");     /* STAB3 (S-1) */
	}
	svc_shared_end(g_broken);               /* laneD: the share's clients stop (or hear of the crash) before GLINK closes */
	list[0] = 0;
	for (unsigned i = 0; i < g_nchan && n < (int)sizeof(list) - 64; i++) {
		n += snprintf(list + n, sizeof(list) - (size_t)n, " \"%s\"(%u%s%s)", g_chan[i].name, g_chan[i].rcid,
		    g_chan[i].offered ? ", OPEN" : g_chan[i].lcid ? ", answered, not acked" : "", g_chan[i].closed ? ", closed" :
		    "");
	}
	say("GLINK after %u s: version %s, %u messages heard, %u sent, the DSP's channels (%u):%s\n", seconds,
	    g_agreed ? "agreed" : "NOT AGREED", g_heard, g_said, g_nchan, g_nchan ? list : " none");
	ok = g_agreed && !g_broken;
	for (unsigned i = 0; level >= 8 && i < g_nchan; i++) {
		if (g_chan[i].lcid != 0) {
			unsigned known = 0;

			for (unsigned r = 0; r < G_REMOTE_INTENTS; r++) {
				known += g_chan[i].ri[r].there;
			}
			say("GLINK: \"%s\": %s, %u messages from the DSP, %u of its intents known\n", g_chan[i].name,
			    g_chan[i].offered ? "open" : "NOT OPEN (our OPEN not acknowledged)", g_chan[i].messages, known);
			ok &= g_chan[i].offered;
		}
	}
	if (level >= 9) {
		say("QRTR: %u packets, HELLO %s / %s, the DSP is node %#x; %u services:\n", q_packets, q_hello_sent ? "sent" :
		    "NOT SENT", q_hello_heard ? "heard" : "NOT HEARD", q_remote, q_nsrv);
		for (unsigned i = 0; i < q_nsrv; i++) {
			say("QRTR:   service %3u (%#x) instance %#x node %u port %u%s\n", q_srv[i].service, q_srv[i].service,
			    q_srv[i].instance, q_srv[i].node, q_srv[i].port, q_srv[i].gone ? " (gone again)" : "");
		}
		mark(M_QRTR, q_hello_heard && q_hello_sent && q_nsrv > 0 ? MARK_OK : MARK_FAIL);
	}
	if (level >= 10) {
		say("GPR: %u packets on adsp_apps; APM %s (state %d, %u answers); PRM %s (opcode %#x, status %#x)\n", gpr_packets,
		    gpr_apm_answers ? "ANSWERS" : apps ? "silent" : "not asked (adsp_apps not open)", (int)gpr_apm_state,
		    gpr_apm_answers, !prm_wanted ? "not asked" : gpr_prm_answers ? "ANSWERS" : "silent", gpr_prm_opcode,
		    gpr_prm_status);
		mark(M_GPR, gpr_apm_answers && gpr_apm_state != 0 && (!prm_wanted || gpr_prm_answers) ? MARK_OK : MARK_FAIL);
	}
	if (level >= 11) {
		say("SNS: %u responses (%u not ok), %u indications, SUID answers %u: accel %s, ambient_light %s; enable %s; "
		    "%u ACCEL SAMPLES at %u Hz asked\n", s_responses, s_results_bad, s_indications, s_suids, s_accel ? "found" :
		    "NOT FOUND", s_light ? "found" : "not found", s_enabled_ack ? "confirmed" : "not confirmed", s_samples,
		    rate_hz);
		if (lux_wanted) {
			say("SNS: light (icelux=1): enable %s, %u LIGHT SAMPLES, the last %d.%03d lux\n", s_light_ack ? "answered" :
			    "not answered", s_light_samples, ice_lux / 1000, ice_lux % 1000);
		}
		mark(M_SNS, s_samples > 0 ? MARK_OK : MARK_FAIL);
	}
	/* qcom_glink_native_remove -> the endpoints' close: CLOSE for each channel of ours, its CLOSE_ACK awaited 300 ms */
	if (level >= 8) {
		uint64_t t1;
		uint32_t keep = 0;

		(void)PE_parse_boot_argn("icedsp_keep", &keep, sizeof(keep));
		if (!g_broken && (keep == 0 || adsp_stop_req)) {
			dsp_stop_first();       /* STAB (B-S2): with icedsp_stopfirst=1 the stop bit first (not for a kept DSP) */
		}
		t1 = now_us();
		g_closing = true;

		for (unsigned i = 0; i < g_nchan; i++) {
			if (g_chan[i].lcid != 0 && !g_chan[i].close_acked) {
				(void)g_send(GC_CLOSE, g_chan[i].lcid, 0, NULL, 0);
			}
		}
		while (now_us() - t1 < 300000ull && !g_broken) {
			g_pump();
			sleep_ms(2);
		}
		dsp_fwatch_look("GLINK closed");        /* STAB3 (S-1) */
	}
	mark(M_GLINK, ok ? MARK_OK : MARK_FAIL);
	return ok;
}

static bool started, dtb_started;
static bool stop_asked_first, stop_first_up;   /* STAB: the stop bit asked before the GLINK CLOSEs; the DSP was up then */

/* the SMP2P stop bit, its stop-ack (or fatal) waited up to 5 s, the bit cleared (qcom_q6v5_request_stop) */
static void
dsp_stop_ask(const char *when)
{
	struct smp2p w;
	uint64_t t0 = now_us();
	uint32_t state = 0;
	bool was_up = their_words(&w) && (slave_kernel(&w) & DSP_READY);

	if (was_up && (slave_kernel(&w) & DSP_FATAL) && dsp_fwatch() != 0) {
		/* STAB3 (S-1): say it was fatal before the stop; icedsp_fwatch=3: not asked (pudding's pre-check) */
		say("stop asked%s: fatal before the stop (slave-kernel %#x)%s\n", when, slave_kernel(&w), (dsp_fwatch() & 2) ?
		    ": not asked" : "");
		if (dsp_fwatch() & 2) {
			mark(M_STOP, MARK_FAIL);
			return;
		}
	}
	if (our_item != 0 && was_up) {
		mark(M_STOP, MARK_BUSY);
		our_stop_bit(true);
		while (now_us() - t0 < 5000000) {
			if (their_words(&w) && ((state = slave_kernel(&w)) & (DSP_STOP_ACK | DSP_FATAL))) {
				break;
			}
			sleep_ms(1);
		}
		say("stop asked%s: %s after %llu ms (slave-kernel %#x)\n", when, (state & DSP_STOP_ACK) ? "acknowledged" :
		    "NOT ACKNOWLEDGED", (now_us() - t0) / 1000, state);
		our_stop_bit(false);
		mark(M_STOP, (state & DSP_STOP_ACK) ? MARK_OK : MARK_FAIL);
	}
}

/*
 * STAB (B-S2), icedsp_stopfirst=1 (default 0: today's order): the stop bit and its stop-ack BEFORE the GLINK CLOSEs, the PAS
 * shutdown last. linux 82152b4a (qcom_q6v5_pas.c:434-449, :1037; in q92h, not in Arch's q92e): on QCS8550 a stop bit set
 * after the GLINK / SMD edges were gone reset the SoC in 19 of 42 host-side crash stops; asked after sysmon and before GLINK
 * / SMD, 0 of 104. The DSP's firmware handles the request while its edges are still there. (No sysmon here: the stop comes
 * first.) Called at both GLINK CLOSE sites (glink_listen's end, svc_down); dsp_stop then does not ask again.
 */
static void
dsp_stop_first(void)
{
	static int arg = -1;

	if (arg < 0) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icedsp_stopfirst", &v, sizeof(v));
		arg = v != 0;
	}
	if (arg && !stop_asked_first) {
		struct smp2p w;

		stop_first_up = their_words(&w) && (slave_kernel(&w) & DSP_READY);      /* (dsp_stop's PAS rule reads it) */
		dsp_stop_ask(" first (icedsp_stopfirst=1: before the GLINK CLOSEs)");
		stop_asked_first = true;
	}
}

static void
dsp_stop(void)
{
	struct smp2p w;
	uint64_t answer = 0;
	bool was_up = stop_asked_first ? stop_first_up : their_words(&w) && (slave_kernel(&w) & DSP_READY);

	if (!stop_asked_first) {
		dsp_stop_ask("");
	}
	stop_asked_first = false;
	mark(M_SHUTDOWN, MARK_BUSY);
	(void)crypto_vote(true);        /* (qcom_scm_pas_shutdown votes it too) */
	/*
	 * adsp.mbn's shutdown only if TrustZone took its init image this boot, or the DSP reads as running (a start of an
	 * earlier boot): run w3-audio-1's never-initialised id 1 answered -3145800.
	 */
	if (main_image.pas_init || was_up) {
		scm("shutdown", SCM_PAS_SHUTDOWN, 1, PAS_ADSP, 0, 0, &answer);
	} else {
		say("shutdown: adsp.mbn never reached TrustZone (no init image) and the DSP is not up: no PAS shutdown of id 1\n");
	}
	if (dtb_started) {
		scm("shutdown dtb", SCM_PAS_SHUTDOWN, 1, PAS_ADSP_DTB, 0, 0, &answer);
	}
	main_image.pas_init = dtb_image.pas_init = false;
	mark(M_SHUTDOWN, MARK_OK);
	mark(M_POWER_DOWN, MARK_BUSY);
	qmp_send("{class: image, res: load_state, name: adsp, val: off}");
	if (rails_held) {
		rails(false);
	}
	(void)lpass_bus_vote(false);
	(void)crypto_vote(false);
	mark(M_POWER_DOWN, MARK_OK);
	started = dtb_started = false;
}

/* the end of a level short of a start: the crypto vote given back, the metadata pages freed, the last mark */
static void
finish(bool ok)
{
	(void)lpass_bus_vote(false);
	(void)crypto_vote(false);
	image_done(&main_image);
	image_done(&dtb_image);
	mark(M_DONE, ok ? MARK_OK : MARK_FAIL);
}

/*
 * ---- the run's end: the stop hook ------------------------------------------------------------------------------------
 *   hakios_iceland_adsp_stop()     from a thread at the run's end (reset-after, loader_return_after, "xl stop"): the
 *                                  thread that runs the DSP is asked to end (adsp_stop_req) and waited for up to 8 s:
 *                                  its clients stop first (the sensors: disables + DEL_CLIENT, 500 ms at most), GLINK
 *                                  closes, the DSP is stopped (stop bit, stop-ack, PAS shutdown, AOSS off, votes back),
 *                                  then bank 8, then bank 7. A DSP left running (icedsp_keep=1) or a thread that does not
 *                                  end in time is stopped from here.
 *   hakios_iceland_adsp_quiesce()  from loader_return() (a panic's end, A3 re-entry), before U-Boot's UFS slot is given
 *                                  back and before pcie_quiesce: a panic's rules -- no message on any channel, no sleep,
 *                                  no lock waited for: the stop bit and 500 ms of spinning for the stop-ack, the PAS
 *                                  shutdown only if TrustZone's lock is free (scm_do try_only), then banks 8 and 7 put
 *                                  back. The AOSS "off" and the RPMh votes are left (a mailbox lock and the shared
 *                                  rails; the next boot's firmware takes them over, as icepcie keeps its rail votes).
 * Each does its part once (adsp_down_once); without icedsp= neither touches anything.
 */
static volatile uint32_t adsp_used;             /* icedsp= was given: there is a thread that may start the DSP */
static volatile uint32_t adsp_thread_live;      /* that thread runs */
static volatile uint32_t adsp_down_once;

static void
dsp_stop_quiet(void)
{
	struct smp2p w;
	uint64_t t0 = now_us(), answer = 0;
	uint32_t state = 0;
	bool was_up;

	if (smem == 0 || ipcc == 0) {
		return;
	}
	was_up = their_words(&w) && (slave_kernel(&w) & DSP_READY);
	if (our_item != 0 && was_up) {
		our_stop_bit(true);
		while (now_us() - t0 < 500000ull) {
			if (their_words(&w) && ((state = slave_kernel(&w)) & (DSP_STOP_ACK | DSP_FATAL))) {
				break;
			}
			delay_for_interval(1, NSEC_PER_MSEC);
		}
		our_stop_bit(false);
		say("quiesce: stop %s after %llu ms (slave-kernel %#x)\n", (state & DSP_STOP_ACK) ? "acknowledged" :
		    "NOT ACKNOWLEDGED", (now_us() - t0) / 1000, state);
	}
	if (main_image.pas_init || was_up) {
		(void)scm_do("shutdown (quiesce)", SCM_PAS_SHUTDOWN, 1, PAS_ADSP, 0, 0, &answer, true);
	}
	if (dtb_started) {
		(void)scm_do("shutdown dtb (quiesce)", SCM_PAS_SHUTDOWN, 1, PAS_ADSP_DTB, 0, 0, &answer, true);
	}
	main_image.pas_init = dtb_image.pas_init = false;
	started = dtb_started = false;
}

/* after the DSP's shutdown: the banks it could reach put back, FastRPC's first, then audio's (each only if set) */
static void
banks_down(void)
{
	fx_teardown();
	dsp_fwatch_look("frpc teardown");       /* STAB3 (S-1) */
	c2_teardown();
}

static void
adsp_down(const char *why, bool quiet)
{
	bool was = started || dtb_started;

	if (!__sync_bool_compare_and_swap(&adsp_down_once, 0, 1)) {
		return;
	}
	if (was) {
		if (quiet) {
			dsp_stop_quiet();
		} else {
			dsp_stop();
		}
	}
	if (fx.live || c2.live || was) {
		banks_down();
		say("stop (%s): the DSP %s; banks 8 / 7 put back where they were set\n", why, was ? "stopped" :
		    "was not running");
	}
}

void
hakios_iceland_adsp_stop(void)
{
	adsp_stop_req = 1;              /* first: a start that has not begun yet must not begin after this */
	if (!adsp_used) {
		return;
	}
	hakios_iceland_ipcc_dsp_kick();         /* DSP1: a thread asleep on the doorbell sees the stop at once */
	for (int i = 0; i < 160 && adsp_thread_live; i++) {
		sleep_ms(50);
	}
	if (adsp_thread_live) {
		say("stop: the DSP's thread has not ended in 8 s: stopped from here with a panic's rules\n");
		adsp_down("stop, the thread did not end", true);
		hakios_iceland_ipcc_off(true);
		return;
	}
	adsp_down("stop", false);
	hakios_iceland_ipcc_off(false);         /* DSP1: the IPCC ids off, the SPI given back (nothing without icedsp_irq) */
}

void
hakios_iceland_adsp_quiesce(void)
{
	adsp_stop_req = 1;
	if (!adsp_used) {
		return;
	}
	hakios_iceland_ipcc_off(true);          /* DSP1: masked only, a panic's rules */
	adsp_down("quiesce", true);
}

/*
 * Level 2's reads, shared by the kit's levels and the service: the blocks mapped (once), SMEM partition 0/2 and the
 * DSP's SMP2P item, its last words, cmd-db (lcx, lmx, CE0, LP0), the RSC id and layout, AOSS. Reads only.
 */
static bool
adsp_reads(void)
{
	uint32_t size = 0, id;
	struct smp2p w;
	char list[200], levels[120];

	mark(M_SMEM, MARK_BUSY);
	if (smem == 0) {
		smem = ml_io_map(SMEM_PHYS, SMEM_SIZE);
		ipcc = ml_io_map(IPCC_PHYS, 0x1000);
		aoss = ml_io_map(AOSS_PHYS, 0x1000);
		rsc = ml_io_map(RSC_PHYS, 0x10000);
		mutex = ml_io_map(MUTEX_PHYS, 0x1000);
		cmd_db = (const uint8_t *)ml_io_map_unmappable(CMD_DB_PHYS, CMD_DB_SIZE, VM_WIMG_WCOMB);
	}
	if (!smem || !ipcc || !aoss || !rsc || !mutex || !cmd_db) {
		say("cannot map the blocks\n");
		mark(M_SMEM, MARK_FAIL);
		return false;
	}
	if (!find_partition()) {
		say("no SMEM partition 0/2: nothing more\n");
		mark(M_SMEM, MARK_FAIL);
		return false;
	}
	list[0] = 0;
	(void)find_item_in(part_offset, part_cacheline, 0, &size, list, sizeof(list));
	say("partition 0/2 at %#lx, items:%s\n", SMEM_PHYS + part_offset, list);
	if (their_words(&w)) {
		show_words("the DSP's item 443 (it has run since power-on)", &w);
	} else {
		say("the DSP's item 443: not there (it has not run since power-on)\n");
	}
	crash_reason();
	lcx_addr = cmd_db_lookup("lcx.lvl", &lcx_top, levels, sizeof(levels));
	say("cmd-db lcx.lvl at %#x, levels%s (highest at position %d)\n", lcx_addr, levels, lcx_top);
	lmx_addr = cmd_db_lookup("lmx.lvl", &lmx_top, levels, sizeof(levels));
	say("cmd-db lmx.lvl at %#x, levels%s (highest at position %d)\n", lmx_addr, levels, lmx_top);
	ce0_addr = cmd_db_lookup("CE0", NULL, NULL, 0);
	lp0_addr = cmd_db_lookup("LP0", NULL, NULL, 0);
	say("cmd-db CE0 (the crypto engine's bus clock) at %#x, LP0 (LPASS's bus to DDR) at %#x\n", ce0_addr, lp0_addr);
	mark(M_SMEM, MARK_OK);
	mark(M_RSC_AOSS, MARK_BUSY);
	id = rd(rsc);
	if ((id >> 16 & 0xff) >= 3) {
		tcs.wait = 0x20; tcs.control = 0x24; tcs.status = 0x28; tcs.enable = 0x2c; tcs.cmd = 0x34; tcs.stride = 24;
	}
	say("RSC drv-2 id %#x (layout v%u): TCS 0 status %#x control %#x; AOSS magic %#x version %u, our link %#x channel "
	    "%#x\n", id, (id >> 16 & 0xff) >= 3 ? 3 : 2, rd(TCS(tcs.status)), rd(TCS(tcs.control)), rd(aoss), rd(aoss + 4),
	    rd(aoss + QMP_OUR_LINK), rd(aoss + QMP_OUR_CHANNEL));
	mark(M_RSC_AOSS, MARK_OK);
	return true;
}

/*
 * Level 3's start, shared by the kit and the service: the rails and CE0 must be in cmd-db; a DSP that reads as running
 * is stopped first; the crypto engine's vote; then adsp_dtb.mbn to TrustZone (init image + mem setup), copied in with
 * copy.
 */
static bool
adsp_prepare(bool copy)
{
	struct smp2p w;

	if (lcx_addr == 0 || lmx_addr == 0 || lcx_top < 0 || lmx_top < 0 || ce0_addr == 0) {
		say("the rails or CE0 are not in cmd-db: stopping\n");
		return false;
	}
	if (their_words(&w) && (slave_kernel(&w) & DSP_READY)) {
		say("the DSP reads as running (slave-kernel %#x): asked to stop and shut down first\n", slave_kernel(&w));
		(void)our_item_ready();
		dsp_stop();
	}
	mark(M_CE_UP, MARK_BUSY);
	if (!crypto_vote(true)) {
		mark(M_CE_UP, MARK_FAIL);
		return false;
	}
	mark(M_CE_UP, MARK_OK);
	return image_load(&dtb_image, copy, M_DTB_INIT, M_DTB_MEM, M_DTB_COPY);
}

/*
 * Level 6's start, shared by the kit and the service, as qcom_pas_start: our SMP2P item, AOSS "on", the rails, the dtb's
 * auth and reset, adsp.mbn loaded and its auth and reset, then "ready" watched (10 s; with glink_next, ended 1 s after
 * ready or at the handover). Needs adsp_reads() and the dtb image loaded (image_load) before. Returns -1 if the DSP was
 * not started (everything given back but finish's part), else 1 if it said ready, 0 if not.
 */
static int
adsp_start(bool glink_next)
{
	struct smp2p w;

	mark(M_ITEM, MARK_BUSY);
	if (!our_item_ready()) {
		mark(M_ITEM, MARK_FAIL);
		return -1;
	}
	mark(M_ITEM, MARK_OK);
	mark(M_AOSS_ON, MARK_BUSY);
	if (!lpass_bus_vote(true) || !qmp_send("{class: image, res: load_state, name: adsp, val: on}")) {
		mark(M_AOSS_ON, MARK_FAIL);
		return -1;
	}
	mark(M_AOSS_ON, MARK_OK);
	mark(M_RAILS_UP, MARK_BUSY);
	if (!rails(true)) {
		mark(M_RAILS_UP, MARK_FAIL);
		qmp_send("{class: image, res: load_state, name: adsp, val: off}");
		return -1;
	}
	mark(M_RAILS_UP, MARK_OK);
	mark(M_DTB_AUTH, MARK_BUSY);
	dtb_started = scm_ok("auth and reset dtb", SCM_PAS_AUTH_AND_RESET, 1, PAS_ADSP_DTB, 0, 0);
	mark(M_DTB_AUTH, dtb_started ? MARK_OK : MARK_FAIL);
	if (dtb_started && image_load(&main_image, true, M_MAIN_INIT, M_MAIN_MEM, M_MAIN_COPY)) {
		mark(M_MAIN_AUTH, MARK_BUSY);
		started = scm_ok("auth and reset", SCM_PAS_AUTH_AND_RESET, 1, PAS_ADSP, 0, 0);
		mark(M_MAIN_AUTH, started ? MARK_OK : MARK_FAIL);
	}
	if (!started) {
		say("the DSP is not started\n");
		dsp_stop();
		return -1;
	}
	(void)crypto_vote(false);       /* (Linux gives it back after each call) */
	mark(M_READY, MARK_BUSY);
	{
		uint64_t t0 = now_us(), ready = 0;
		struct smp2p last_words;
		bool have = false, handed = false;
		unsigned changes = 0;

		bzero(&last_words, sizeof(last_words));
		say("TrustZone has started the DSP: watching its SMP2P item for 10 s\n");
		while (now_us() - t0 < (ready ? 13000000ull : 10000000ull) && !adsp_stop_req) {
			/* level 7: GLINK as Linux's subdevice start, right after "ready" (and the handover, if it comes soon) */
			if (glink_next && ready && (handed || now_us() - ready > 1000000ull)) {
				break;
			}
			if (their_words(&w) && (!have || memcmp(&w, &last_words, sizeof(w)) != 0)) {
				uint32_t s = slave_kernel(&w);
				char when[64];

				snprintf(when, sizeof(when), "+%llu ms: their item %s", (now_us() - t0) / 1000, have ? "changes" : "appears");
				if (changes++ < 20) {
					show_words(when, &w);
				}
				last_words = w;
				have = true;
				if ((s & DSP_READY) && !ready) {
					ready = now_us();
					say("THE ADSP IS UP (slave-kernel %#x) %llu ms after its start\n", s, (ready - t0) / 1000);
				}
				if ((s & DSP_HANDOVER) && !handed) {
					handed = true;
					say("handover: the DSP has its own votes; ours given back\n");
					if (rails_held) {
						rails(false);
					}
					(void)lpass_bus_vote(false);    /* (qcom_q6v5_handover_interrupt) */
				}
				if (s & DSP_FATAL) {
					say("THE ADSP HAS GIVEN UP\n");
					crash_reason();
					break;
				}
			}
			sleep_ms(1);
		}
		if (!ready) {
			say("%s\n", have ? "the DSP runs but has not said ready" : "not a word from the DSP");
			crash_reason();
		}
		return ready != 0;
	}
}

/*
 * The levels (icedsp=N), each one adding the next riskier kind of access:
 *   1  RAM only: /chosen's two images and their ELF headers (no register, no SMEM)
 *   2  + reads: SMEM (partition 0/2, the DSP's SMP2P item, last words), cmd-db (lcx, lmx, CE0), RSC id + TCS 0, AOSS
 *   3  + the first writes: RPMh CE0 vote, TZ PAS init image + mem setup for adsp_dtb.mbn only (nothing copied)
 *   4  + adsp_dtb.mbn copied in (read back), adsp.mbn init image + mem setup + copied in (read back); not started
 *   5  + the power path without a start: our SMP2P item, AOSS "adsp on", lcx/lmx up, 2 s, rails back, AOSS "off"
 *   7  as 6, and once the DSP is up: GLINK over SMEM (version, the DSP's channels listed, icedsp_glink_s (8) s; mark 21)
 *   8  + "IPCRTR", "adsp_apps", "glink_ssr" opened both ways, 48 receive intents offered (24/16/8), closed at the end
 *   9  + QRTR on IPCRTR: HELLO both ways, the DSP's NEW_SERVER list (mark 22)
 *  10  + GPR on adsp_apps: APM_CMD_GET_SPF_STATE (asked again after 1 s), then a PRM GET_CFG (mark 23; icedsp_glink_s 12)
 *  11  + sensors over SNS (QMI 400): SUID accel / ambient_light, accel at 10 Hz for 5 s, disabled (mark 24; 22 s)
 *   6  + the start as Linux's qcom_pas_start: power, dtb auth and reset, adsp.mbn init + copy + auth and reset,
 *        "ready" watched 10 s, held 15 s, stopped (icedsp_keep=1: left running)
 * Before run ipad16 (01:43, hung) there were three: 1 = today's 2, 2 = today's 4 (without the CE0 vote), 3 = 6.
 * All TZ calls under hakios_iceland_scm_lock (shared with the GPU kit). The thread runs bound to the highest-numbered processor, never the boot
 * processor (which loader_return_after's end of the run needs).
 */
static void
icedsp_levels(void *parameter)
{
	uint32_t stage = (uint32_t)(uintptr_t)parameter, hold_s = 15, keep = 0;
	int last = ml_get_max_cpu_number();
	struct smp2p w;

	PE_parse_boot_argn("icedsp_keep", &keep, sizeof(keep));
	if (last > 0 && cpu_to_processor(last) != PROCESSOR_NULL) {
		thread_bind(cpu_to_processor(last));
		thread_block(THREAD_CONTINUE_NULL);
	}
	sleep_ms(3000);
	{
		uint32_t audio = 0;

		if (PE_parse_boot_argn("iceaudio", &audio, sizeof(audio)) && audio != 0) {
			smmu_survey();          /* read only, before anything else */
		}
	}
	say("stage %u (hold %u s, keep %u, crypto vote %u), on cpu %d of 0..%d\n", stage, hold_s, keep, 1u, cpu_number(),
	    last);
	/* DSP1 (01 Dec): off by default; refuses on QEMU by itself */
	if (stage >= 7) {
		(void)hakios_iceland_ipcc_start();      /* icedsp_irq=1: the SPI routed to this bound CPU */
	}

	/* 1: RAM only */
	mark(M_PARSE, MARK_BUSY);
	bool have_dtb = image_find(&dtb_image), have_main = image_find(&main_image);

	mark(M_PARSE, have_dtb && have_main ? MARK_OK : MARK_FAIL);
	if ((!have_dtb || !have_main) && stage > 2) {
		say("an image is missing: reads only (level 2)\n");
		stage = 2;
	}
	if (stage < 2 || psci_smp_hvc) {
		if (psci_smp_hvc && stage >= 2) {
			say("PSCI is over hvc here: QEMU, not the Pad: level 1 only, no block touched\n");
		}
		finish(have_dtb && have_main);
		return;
	}

	/* 2: reads */
	if (!adsp_reads()) {
		finish(false);
		return;
	}
	if (stage < 3) {
		finish(true);
		return;
	}
	/* 3: the crypto engine's vote, then TrustZone for the dtb image (copied from level 4 on) */
	if (!adsp_prepare(stage >= 4)) {
		finish(false);
		return;
	}
	if (stage < 4) {
		say("icedsp=3: TrustZone took adsp_dtb.mbn's metadata and region; nothing copied, not started\n");
		finish(true);
		return;
	}

	/* 4, 5: the main image too, and (5) the power path; not started */
	if (stage < 6) {
		/*
		 * (Not Linux's order: qcom_pas_start TZ-initialises adsp.mbn only after the dtb's auth and reset. A refusal here
		 * says nothing about level 6, so level 5 goes on to the power path all the same.)
		 */
		bool main_ok = image_load(&main_image, true, M_MAIN_INIT, M_MAIN_MEM, M_MAIN_COPY);

		if (!main_ok && stage < 5) {
			finish(false);
			return;
		}
		say("icedsp=4: %s; not started\n", main_ok ? "both images in place and accepted by TrustZone" :
		    "adsp.mbn not taken before the dtb's auth (Linux never asks that early): the power path all the same");
		if (stage == 5) {
			bool ok;

			mark(M_ITEM, MARK_BUSY);
			ok = our_item_ready();
			mark(M_ITEM, ok ? MARK_OK : MARK_FAIL);
			if (ok) {
				mark(M_AOSS_ON, MARK_BUSY);
				ok = lpass_bus_vote(true) && qmp_send("{class: image, res: load_state, name: adsp, val: on}");
				mark(M_AOSS_ON, ok ? MARK_OK : MARK_FAIL);
			}
			if (ok) {
				mark(M_RAILS_UP, MARK_BUSY);
				ok = rails(true);
				mark(M_RAILS_UP, ok ? MARK_OK : MARK_FAIL);
				sleep_ms(2000);
			}
			mark(M_POWER_DOWN, MARK_BUSY);
			if (rails_held) {
				rails(false);
			}
			qmp_send("{class: image, res: load_state, name: adsp, val: off}");
			(void)lpass_bus_vote(false);
			(void)crypto_vote(false);
			mark(M_POWER_DOWN, MARK_OK);
			say("icedsp=5: the power path went up and down again (%s); not started\n", ok ? "every step taken" :
			    "NOT every step taken");
			finish(ok && main_ok);
			return;
		}
		finish(true);
		return;
	}

	/* 6: start, as qcom_pas_start */
	int st = adsp_start(stage >= 7);

	if (st < 0) {
		finish(false);
		return;
	}
	bool up = st > 0;
	if (up) {
		adsp_pack_drop();
	}
	if (stage >= 7) {
		uint32_t glink_s = stage >= 11 ? 22 : stage >= 10 ? 12 : 8, audio = 0;

		if (((PE_parse_boot_argn("iceaudio", &audio, sizeof(audio)) && audio != 0) ||
		    (PE_parse_boot_argn("icesmmu", &audio, sizeof(audio)) && audio != 0)) && glink_s < 30) {
			glink_s = 30;
		}
		PE_parse_boot_argn("icedsp_glink_s", &glink_s, sizeof(glink_s));
		if (up && !adsp_stop_req) {
			(void)glink_listen(stage, glink_s);
		} else {
			mark(M_GLINK, MARK_FAIL);
			if (stage >= 9) {
				mark(M_QRTR, MARK_FAIL);
			}
			if (stage >= 10) {
				mark(M_GPR, MARK_FAIL);
			}
			if (stage >= 11) {
				mark(M_SNS, MARK_FAIL);
			}
			say("GLINK: not tried (the DSP is not up)\n");
		}
	}
	if (keep && !adsp_stop_req) {
		mark(M_READY, up ? MARK_OK : MARK_FAIL);
		image_done(&main_image);
		image_done(&dtb_image);
		say("icedsp_keep=1: left running (the run's end stops it: hakios_iceland_adsp_stop / _quiesce)\n");
		mark(M_DONE, up ? MARK_OK : MARK_FAIL);
		return;
	}
	for (uint32_t ms = 0; ms < hold_s * 1000 && !adsp_stop_req; ms += 50) {
		sleep_ms(50);
	}
	mark(M_READY, up ? MARK_OK : MARK_FAIL);
	say("stopping after %s\n", adsp_stop_req ? "the run's end asked" : "the hold");
	dsp_stop();
	if (their_words(&w)) {
		show_words("their item after the stop", &w);
	}
	banks_down();           /* (bank 8 may have been left set for a late answer, or by icefrpc_keep=1) */
	finish(up);
}

static void
icedsp_thread(void *parameter, __unused wait_result_t result)
{
	icedsp_levels(parameter);
	adsp_thread_live = 0;
}

/*
 * ---- The speaker amplifiers (boot-arg iceamp=N, audio level A) ------------------------------------------------------
 * The Pad's speakers: six TFA9865 ("goodix,tfa9865-iceland", the project's sound/soc/codecs/tfa9865.c), fed by LPASS
 * PRIMARY_TDM_RX_0. Two buses (kaanapali-oneplus-iceland.dts):
 *   i2c0  (i2c@a80000, QUP1 SE0; qup_i2c0_data_clk: SDA gpio80, SCL gpio83, bias-pull-up): TopLeft 0x34 (reset gpio2),
 *         BottomLeft 0x36 (gpio114), MidLeft 0x37 (gpio115);
 *   i2c22 (i2c@1a8c000, QUP4 SE3; qup_i2c22_data_clk: SDA gpio121, SCL gpio84): TopRight 0x34 (gpio160), BottomRight
 *         0x36 (gpio116), MidRight 0x37 (gpio117);
 * resets active low; vddio vreg_l15b_1p8. None of these pins is in the DT's gpio-reserved-ranges (36-43, 74, 119-120,
 * 144-147). The serial engines are not used: on this SoC their FIFO interface may be disabled (DT: GPI DMA), and an
 * unclocked serial engine must not be read -- as the touch kit does for its SPI, the two lines are driven by hand
 * (open drain: a line is pulled low by enabling the pin's output at 0, and released by disabling it; the DT's pull-up
 * does the rest), at iceamp_khz (amp_clock), clock stretching honoured, and given back to the serial engine as found.
 * tfa9865.c: 8-bit register numbers, 16-bit values, most significant byte first (regmap default); PRODUCT 0x03 reads
 * 0x9866 (TFA9864/65/66 told apart by 0xf3/0xf4), DEVICE_CONTROL 0x00 (bit 0 power down, bit 1 reset, bit 3 amplifier),
 * SYS_CONTROL1 0x01 (bit 2 MANSCONF), STATUS2 0x12 (manager state, bits 0-3).
 *   iceamp=1  read only: the six reset pins and four bus pins reported; per bus, the lines checked idle; each amplifier
 *             addressed and PRODUCT, DEVICE_CONTROL, SYS_CONTROL1, STATUS2 read (a register read = the register number
 *             written as the pointer, then a repeated-start read: no amplifier register is written). Nothing else.
 *   iceamp=2  level B: + each amplifier initialised as tfa9865_i2c_probe (amp_init), left powered down and muted, read
 *             back (amp_check); every write logged (iceamp_log=0: only failures).
 */
#define AMP_TLMM_PHYS           0x0f100000UL
#define AMP_TLMM_SIZE           0xb0000UL               /* up to gpio175: ours go to gpio160 */
#define AMP_CTL(n)              (amp_tlmm + 0x1000UL * (n))
#define AMP_IO(n)               (amp_tlmm + 0x1000UL * (n) + 0x4)
#define AMP_CTL_OE              (1u << 9)
#define AMP_CTL_EGPIO_PRESENT   (1u << 11)
#define AMP_CTL_EGPIO_ENABLE    (1u << 12)
#define AMP_PULL_UP             3u

static vm_offset_t amp_tlmm;
static unsigned amp_sda, amp_scl;
static volatile bool amp_thread_busy;   /* iceamp's thread owns the two buses (level D waits for it) */
static uint32_t amp_half_ticks;         /* the half period in timebase ticks; 0: not set yet */
static uint32_t amp_ms_ticks;           /* 1 ms in timebase ticks */
static uint32_t amp_khz;

/*
 * P123-T3, iceamp_khz (built in 400; 100 = as until then): the bus clock. 400 is what both buses have in the owner's Linux on this
 * tablet (kaanapali-oneplus-iceland.dts, i2c0 and i2c22), so the six chips and the lines' pull-ups are known to take it. The
 * processor waits for all of it: at 100 kHz a look at the six took it 26 ms, four times a second while sound plays; now some 12.
 * The bus itself stays well under 400 kHz, for each of the 335 pin accesses of a register read takes about 0.7 us: a period of the
 * clock is 5.9 us, 2.6 of them low at the least (a 400 kHz bus asks for 1.3) and 3.0 high (0.6).
 * In timebase ticks, whatever a tick is (24 MHz: 30 for half a period).
 */
static void
amp_clock(void)
{
	uint32_t khz = 400;
	uint64_t t = 0;

	(void)PE_parse_boot_argn("iceamp_khz", &khz, sizeof(khz));
	amp_khz = khz < 100 ? 100 : LESSER(khz, 400u);
	nanoseconds_to_absolutetime(NSEC_PER_MSEC, &t);
	amp_ms_ticks = (uint32_t)t;
	nanoseconds_to_absolutetime(NSEC_PER_SEC / (2000ull * amp_khz), &t);
	amp_half_ticks = t ? (uint32_t)t : 1;         /* last: the waits take a half period of 0 as "not set yet" */
}

static const struct {
	const char *bus;
	unsigned sda, scl;
} amp_bus[2] = { { "i2c0", 80, 83 }, { "i2c22", 121, 84 } };

static const struct {
	const char *name;
	unsigned bus, addr, reset;
} amp_dev[6] = {
	{ "TopLeft", 0, 0x34, 2 }, { "BottomLeft", 0, 0x36, 114 }, { "MidLeft", 0, 0x37, 115 },
	{ "TopRight", 1, 0x34, 160 }, { "BottomRight", 1, 0x36, 116 }, { "MidRight", 1, 0x37, 117 },
};

static inline void
amp_wait(void)
{
	uint64_t until;

	if (__improbable(amp_half_ticks == 0)) {
		amp_clock();
	}
	until = mach_absolute_time() + amp_half_ticks;
	while (mach_absolute_time() < until) {
	}
}

/* a pin as a GPIO input with the pull-up, its output latch 0: OE on pulls the line low */
static void
amp_pin_gpio(unsigned pin)
{
	uint32_t v = rd(AMP_CTL(pin)) & ~(0x3ffu);

	wr(AMP_IO(pin), 0);
	v |= AMP_PULL_UP | 0u << 2 | 0u << 6;   /* function 0 = GPIO, 2 mA (the DT's drive-strength) */
	if (v & AMP_CTL_EGPIO_PRESENT) {
		v |= AMP_CTL_EGPIO_ENABLE;
	}
	wr(AMP_CTL(pin), v);
	settle();
}

static inline void
amp_low(unsigned pin)
{
	wr(AMP_CTL(pin), rd(AMP_CTL(pin)) | AMP_CTL_OE);
	settle();
}

static inline void
amp_release(unsigned pin)
{
	wr(AMP_CTL(pin), rd(AMP_CTL(pin)) & ~AMP_CTL_OE);
	settle();
}

static inline unsigned
amp_level(unsigned pin)
{
	return rd(AMP_IO(pin)) & 1;
}

/* SCL released and allowed to rise (the slave may stretch it), at most 1 ms */
static bool
amp_scl_high(void)
{
	uint64_t until;

	amp_release(amp_scl);
	if (__improbable(amp_half_ticks == 0)) {
		amp_clock();
	}
	until = mach_absolute_time() + amp_ms_ticks;
	while (!amp_level(amp_scl)) {
		if (mach_absolute_time() > until) {
			return false;
		}
	}
	amp_wait();
	return true;
}

static void
amp_start(void)
{
	amp_release(amp_sda);
	(void)amp_scl_high();
	amp_low(amp_sda);
	amp_wait();
	amp_low(amp_scl);
	amp_wait();
}

static void
amp_stop(void)
{
	amp_low(amp_sda);
	amp_wait();
	(void)amp_scl_high();
	amp_release(amp_sda);
	amp_wait();
}

/* one byte out, MSB first; true if the slave acknowledged */
static bool
amp_out(uint8_t b)
{
	bool ack;

	for (int i = 7; i >= 0; i--) {
		if (b >> i & 1) {
			amp_release(amp_sda);
		} else {
			amp_low(amp_sda);
		}
		amp_wait();
		if (!amp_scl_high()) {
			return false;
		}
		amp_low(amp_scl);
		amp_wait();
	}
	amp_release(amp_sda);
	amp_wait();
	if (!amp_scl_high()) {
		return false;
	}
	ack = amp_level(amp_sda) == 0;
	amp_low(amp_scl);
	amp_wait();
	return ack;
}

static uint8_t
amp_in(bool ack)
{
	uint8_t b = 0;

	amp_release(amp_sda);
	for (int i = 7; i >= 0; i--) {
		amp_wait();
		(void)amp_scl_high();
		b |= (uint8_t)(amp_level(amp_sda) << i);
		amp_low(amp_scl);
	}
	if (ack) {
		amp_low(amp_sda);
	}
	amp_wait();
	(void)amp_scl_high();
	amp_low(amp_scl);
	amp_release(amp_sda);
	amp_wait();
	return b;
}

/* a 16-bit register read (tfa9865 regmap: 8-bit register, 16-bit value, MSB first); -1 if not acknowledged */
static int32_t
amp_read(unsigned addr, uint8_t reg)
{
	uint8_t hi, lo;

	amp_start();
	if (!amp_out((uint8_t)(addr << 1)) || !amp_out(reg)) {
		amp_stop();
		return -1;
	}
	amp_start();                            /* repeated start */
	if (!amp_out((uint8_t)(addr << 1 | 1))) {
		amp_stop();
		return -1;
	}
	hi = amp_in(true);
	lo = amp_in(false);
	amp_stop();
	return hi << 8 | lo;
}

/* a 16-bit register write, MSB first; true if every byte was acknowledged */
static bool
amp_write(unsigned addr, uint8_t reg, uint16_t val)
{
	bool ok;

	amp_start();
	ok = amp_out((uint8_t)(addr << 1)) && amp_out(reg) && amp_out((uint8_t)(val >> 8)) && amp_out((uint8_t)val);
	amp_stop();
	return ok;
}

static bool amp_log_writes = true;
static unsigned amp_writes, amp_write_fails;

static void
amp_w(unsigned addr, uint8_t reg, uint16_t val)
{
	bool ok = amp_write(addr, reg, val);

	amp_writes++;
	amp_write_fails += !ok;
	if (!ok) {
		iceaud_heal_mark_lost();	/* A3: an amp write was not acknowledged */
	}
	if (amp_log_writes || !ok) {
		say("amp: %#x w %#04x = %#06x%s\n", addr, reg, val, ok ? "" : ": NOT ACKNOWLEDGED");
	}
}

/*
 * The bus cleared (I2C-bus spec 3.1.16, Linux's i2c_generic_scl_recovery): SDA released, 9 SCL pulses (a slave that
 * was left inside a byte -- e.g. by the pad mux glitch when the pins went back to the serial engine and came back to
 * GPIO -- shifts it out and lets SDA go), then a STOP (SDA low while SCL is low, SCL up, SDA up). No slave register is
 * written: 9 clocks with SDA high can only complete an address byte 0x7f/0xff, which no amplifier answers.
 */
static void
amp_bus_clear(void)
{
	amp_release(amp_sda);
	amp_wait();
	for (int i = 0; i < 9; i++) {
		amp_low(amp_scl);
		amp_wait();
		(void)amp_scl_high();
	}
	amp_low(amp_scl);
	amp_wait();
	amp_stop();
}

/*
 * A read that is retried (at most 3 tries, the bus cleared between them). ipad17g (31 Oct): the first transaction
 * after each amp_bus_take of a bus that had been given back before -- always 0x34, the first on each bus -- was not
 * acknowledged, every later one was; tfa9865.c's regmap never meets that (the GENI controller owns its pins).
 */
static int32_t
amp_read_retry(unsigned addr, uint8_t reg)
{
	int32_t v = -1;

	for (int t = 0; t < 3; t++) {
		v = amp_read(addr, reg);
		if (v >= 0) {
			if (t > 0) {
				say("amp: %#x r %#04x: answered on try %d (after a bus clear)\n", addr, reg, t + 1);
			}
			break;
		}
		amp_bus_clear();
	}
	return v;
}

/* regmap_update_bits: the read retried; nothing is written from a failed read */
static int32_t
amp_update(unsigned addr, uint8_t reg, uint16_t mask, uint16_t bits)
{
	int32_t v = amp_read_retry(addr, reg);

	if (v < 0) {
		say("amp: %#x r %#04x: NO ANSWER after 3 tries (update not done)\n", addr, reg);
		return -1;
	}
	amp_w(addr, reg, (uint16_t)((v & ~mask) | (bits & mask)));
	return v;
}

/* STATUS2's manager state polled (regmap_read_poll_timeout: 50 us there; here up to 20 reads, ~10 ms) */
static int32_t
amp_poll_state(unsigned addr, bool want_nonzero)
{
	int32_t v = -1;

	for (int i = 0; i < 20; i++) {
		v = amp_read(addr, 0x12);
		if (v >= 0 && ((v & 0xf) != 0) == want_nonzero) {
			break;
		}
	}
	return v;
}

struct amp_reg {
	uint8_t reg;
	uint16_t val;
};

/* tfa9865.c tfa9865_init's per-variant settings (the three it knows) */
static const struct amp_reg amp_9864[] = {
	{ 0x00, 0xf241 }, { 0x02, 0x0628 }, { 0x50, 0xc000 }, { 0x5a, 0x5f4c }, { 0x5b, 0x74e2 }, { 0x5c, 0x302b },
	{ 0x5f, 0x00a0 }, { 0x62, 0x05c6 }, { 0x63, 0x80d4 }, { 0x67, 0x0066 }, { 0x68, 0x0820 }, { 0x74, 0x60f0 },
	{ 0x75, 0x0e00 }, { 0x76, 0xbf00 }, { 0x78, 0x0001 }, { 0x7c, 0x10f2 }, { 0xcf, 0x2cd7 }, { 0xd7, 0x1000 },
	{ 0xdd, 0x0036 },
};
static const struct amp_reg amp_9865_mn[] = {
	{ 0x00, 0xf241 }, { 0x02, 0x0628 }, { 0x50, 0xc000 }, { 0x5a, 0x5f4c }, { 0x5b, 0x74e2 }, { 0x5c, 0x302b },
	{ 0x5f, 0x00a0 }, { 0x62, 0x05c6 }, { 0x63, 0x80d4 }, { 0x67, 0x0066 }, { 0x68, 0x0820 }, { 0x74, 0x60f0 },
	{ 0x75, 0x0e00 }, { 0x78, 0x0001 }, { 0x7c, 0x10f2 }, { 0xcf, 0x2cd7 }, { 0xd7, 0x1000 }, { 0xdd, 0x0036 },
};
/* tfa9865.c's iceland device lists (tfa,devindex order) and the TDM setup from stock's container */
static const struct amp_reg amp_dev_0_34_36[] = {
	{ 0x20, 0x0021 }, { 0x21, 0x100f }, { 0x02, 0x0c28 }, { 0x87, 0x0000 }, { 0x67, 0x0621 }, { 0x7c, 0x50f2 },
	{ 0x63, 0x90d4 }, { 0x62, 0x05c4 }, { 0x68, 0x0914 }, { 0x5a, 0x2d8e }, { 0x74, 0x6120 }, { 0x08, 0x0042 },
	{ 0x5b, 0x6095 }, { 0x5c, 0x330b }, { 0x01, 0x0084 }, { 0x00, 0xf251 },
};
static const struct amp_reg amp_dev_0_37[] = {
	{ 0x20, 0x0021 }, { 0x21, 0x100f }, { 0x02, 0x0c28 }, { 0x87, 0x0000 }, { 0x67, 0x0616 }, { 0x7c, 0x50f2 },
	{ 0x63, 0x90d4 }, { 0x62, 0x05c4 }, { 0x68, 0x0914 }, { 0x5a, 0x2d8e }, { 0x74, 0x6120 }, { 0x08, 0x0042 },
	{ 0x5b, 0x6095 }, { 0x5c, 0x330b }, { 0x01, 0x0084 }, { 0x76, 0xf000 }, { 0x5f, 0x00a0 }, { 0x00, 0xf251 },
};
static const struct amp_reg amp_dev_22_34_36[] = {
	{ 0x20, 0x0001 }, { 0x21, 0x100f }, { 0x02, 0x0c28 }, { 0x87, 0x0000 }, { 0x67, 0x0621 }, { 0x7c, 0x50f2 },
	{ 0x63, 0x90d4 }, { 0x62, 0x05c4 }, { 0x68, 0x0914 }, { 0x5a, 0x2d8e }, { 0x74, 0x6120 }, { 0x08, 0x0042 },
	{ 0x5b, 0x6095 }, { 0x5c, 0x330b }, { 0x01, 0x0084 }, { 0x00, 0xf251 },
};
static const struct amp_reg amp_dev_22_37[] = {
	{ 0x20, 0x0001 }, { 0x21, 0x100f }, { 0x02, 0x0c28 }, { 0x87, 0x0000 }, { 0x67, 0x0616 }, { 0x7c, 0x50f2 },
	{ 0x63, 0x90d4 }, { 0x62, 0x05c4 }, { 0x68, 0x0914 }, { 0x5a, 0x2d8e }, { 0x74, 0x6120 }, { 0x08, 0x0042 },
	{ 0x5b, 0x6095 }, { 0x5c, 0x330b }, { 0x01, 0x0084 }, { 0x76, 0xf000 }, { 0x5f, 0x00a0 }, { 0x00, 0xf251 },
};
/* (amp_dev[] order: TopLeft, BottomLeft, MidLeft, TopRight, BottomRight, MidRight = tfa,devindex 0-5) */
static const struct {
	const struct amp_reg *regs;
	unsigned count;
	uint16_t r21, r22;
} amp_cfg[6] = {
	{ amp_dev_0_34_36, 16, 0x101f, 0x0210 }, { amp_dev_0_34_36, 16, 0x321f, 0x0212 },
	{ amp_dev_0_37, 18, 0x541f, 0x0214 }, { amp_dev_22_34_36, 16, 0x011f, 0x0211 },
	{ amp_dev_22_34_36, 16, 0x231f, 0x0213 }, { amp_dev_22_37, 18, 0x451f, 0x0215 },
};

/*
 * Level B (iceamp=2): tfa9865_i2c_probe's init for amplifier d, then left powered down and muted:
 * soft reset (DEVICE_CONTROL = RESET), PRODUCT 0x9866, powered up on its own oscillator (MANAOOSC 0) for the variant
 * reads (0xf3 / 0xf4 / 0xf0 / 0x06), the key unlock (HIDDEN_CODE, EFUSE_B ^ 0x5a into KEY1, KEY2 0x5a), the variant's
 * settings, powered down again (manager state 0, MANAOOSC 1), interrupts cleared and enabled as the driver does, the
 * board's device list and TDM setup (0x20 0x6f91, 0x21, 0x22) -- DEVICE_CONTROL ends at 0xf251: power down 1,
 * amplifier enable 0. Then, beyond the driver: MISC_CONTROL H_MUTE (0x58 bit 1) set. The reset GPIOs are not pulsed
 * (found high, not driven: the I2C soft reset stands in). The amplifier gain is not a field tfa9865.c knows: the
 * board's values stay (the tone's level is capped digitally in level D).
 */
/*
 * w4-audio (16 Nov, "never louder than stock"): the amplifier's two level fields read back after the lists, powered down
 * and muted: the attenuation of the TDM input (0x5f bits 9:5; stock's container and the driver: 5, more is quieter) and
 * the largest boost voltage (0x76 bits 15:8; stock's container 0xf0 on all six; the driver writes 0xf0 to the middle pair
 * and leaves the other four at what the chip has). Only ever towards quiet: an attenuation under 5 is set to 5, a boost
 * voltage above 0xf0 to 0xf0 (the same two registers the lists write: no new kind of write); anything else is left.
 */
/*
 * w4-audio round 6 (16 Nov): the boost ceiling and the limiter, now that run w4-audio-r5c-stock-1 showed the booster in
 * use at the stock level (0x11 BSTMS / VGBS on the pair that played). What stock has on THIS tablet, all six
 * amplifiers: the owner's Linux audit, build/wf/audit/AUDIT-TABLE.md rows A24 and A27-A29, checked against OxygenOS
 * 11.A.38's /odm/firmware/tfa98xx.cnt (priv/tfa-verify.py):
 *   0x76 DCVOS (bits 15:8) 0xf0 on all six -- the 0xd7 of other boards' tfa9865.c (and of this board's driver until the
 *   owner's decision of 11 Oct, "the middle amplifiers to exactly stock": 0xd700 -> 0xf000) is BELOW this tablet's
 *   stock, not stock; 0x5f TDMSPKG (bits 9:5) 5; the battery safeguard's 0x5a 0x2d8e, 0x5b 0x6095, 0x5c 0x330b (the
 *   board lists above, "the tuning registers 0x5a-0x5c": same as stock); 0x50 0xc000 (the variant's list: the
 *   safeguard bypassed, in stock too).
 * amp_levels() reads the six registers and compares: at the init (where a value off stock is written again, the same
 * registers the lists write) and at every power-up (where it only reports; a boost ceiling above the wanted one or an
 * attenuation under 5 there makes the guard's next poll an alarm). iceamp_dcvos=N (0xa0 .. 0xf0, default 0xf0) lowers
 * the boost ceiling of all six: only ever towards quiet.
 */
static const uint16_t amp_stock_lim[4][2] = { { 0x50, 0xc000 }, { 0x5a, 0x2d8e }, { 0x5b, 0x6095 }, { 0x5c, 0x330b } };
static uint32_t amp_dcvos = 0xf0;
static bool amp_level_alarm;

static bool
amp_levels(unsigned d, const char *when, bool fix)
{
	unsigned a = amp_dev[d].addr;
	int32_t g = amp_read_retry(a, 0x5f), v = amp_read_retry(a, 0x76), l[4];
	bool read_ok = g >= 0 && v >= 0, lim_ok = true, loud, stock;

	for (unsigned i = 0; i < 4; i++) {
		l[i] = amp_read_retry(a, (uint8_t)amp_stock_lim[i][0]);
		read_ok &= l[i] >= 0;
		lim_ok &= l[i] == (int32_t)amp_stock_lim[i][1];
	}
	loud = read_ok && (((g >> 5) & 0x1f) < 5 || (uint32_t)((v >> 8) & 0xff) > amp_dcvos);
	stock = read_ok && lim_ok && (uint32_t)((v >> 8) & 0xff) == amp_dcvos && ((g >> 5) & 0x1f) == 5;
	say_if(!stock || fix, "amp: levels %s: %s: 0x76 %#x (boost ceiling %#x; wanted %#x, stock 0xf0) 0x5f %#x (attenuation %d; stock "
	    "5) 0x50 %#x 0x5a %#x 0x5b %#x 0x5c %#x (stock 0xc000 0x2d8e 0x6095 0x330b): %s\n", when, amp_dev[d].name, v,
	    v < 0 ? 0 : (v >> 8) & 0xff, amp_dcvos, g, g < 0 ? -1 : (g >> 5) & 0x1f, l[0], l[1], l[2], l[3],
	    !read_ok ? "A READ FAILED" : loud ? "ABOVE STOCK" : !stock ? "NOT AS STOCK" : "AS STOCK");
	if (!fix) {
		return read_ok && !loud;
	}
	if (g >= 0 && ((g >> 5) & 0x1f) < 5) {
		amp_update(a, 0x5f, 0x03e0, 5u << 5);
	}
	if (v >= 0 && (uint32_t)((v >> 8) & 0xff) != amp_dcvos && ((uint32_t)((v >> 8) & 0xff) > amp_dcvos || amp_dcvos < 0xf0)) {
		amp_update(a, 0x76, 0xff00, (uint16_t)(amp_dcvos << 8));
	}
	for (unsigned i = 1; i < 4; i++) {              /* (0x50 is only reported: its bits 13 / 14 are commands) */
		if (l[i] >= 0 && l[i] != (int32_t)amp_stock_lim[i][1]) {
			amp_w(a, (uint8_t)amp_stock_lim[i][0], amp_stock_lim[i][1]);
		}
	}
	return read_ok;
}

static void
amp_gain_fields(unsigned d)
{
	unsigned a = amp_dev[d].addr;
	int32_t g = amp_read(a, 0x5f), v = amp_read(a, 0x76);
	bool g_low = g >= 0 && ((g >> 5) & 0x1f) < 5, v_high = v >= 0 && ((v >> 8) & 0xff) > 0xf0;

	say("amp: %s: level fields: 0x5f %#x (attenuation %d; stock 5), 0x76 %#x (boost voltage field %#x; stock 0xf0)%s%s%s\n",
	    amp_dev[d].name, g, g < 0 ? -1 : (g >> 5) & 0x1f, v, v < 0 ? 0 : (v >> 8) & 0xff,
	    g < 0 || v < 0 ? ": A READ FAILED" : "", g_low ? ": attenuation UNDER stock, set to 5" : "",
	    v_high ? ": boost voltage ABOVE stock, set to 0xf0" : "");
	if (g_low) {
		amp_update(a, 0x5f, 0x03e0, 5u << 5);
	}
	if (v_high) {
		amp_update(a, 0x76, 0xff00, 0xf000);
	}
	if (!amp_levels(d, "at the init", true)) {
		return;
	}
	(void)amp_levels(d, "at the init, read again", false);
}

static bool
amp_init(unsigned d)
{
	unsigned a = amp_dev[d].addr;
	int32_t product, v, version;
	bool n_variant;
	uint16_t key;
	const struct amp_reg *list = NULL;
	unsigned count = 0;

	amp_w(a, 0x00, 0x0002);
	product = amp_read(a, 0x03);
	if (product != 0x9866) {
		say("amp: %s: product %#x after the reset: not initialised\n", amp_dev[d].name, product);
		return false;
	}
	amp_update(a, 0x00, 0x0001, 0);                         /* power down 0 */
	amp_update(a, 0x04, 0x0040, 0);                         /* MANAOOSC 0 */
	v = amp_poll_state(a, true);
	say("amp: %s: up for the variant reads, STATUS2 %#x\n", amp_dev[d].name, v);
	v = amp_read(a, 0xf3);
	if (v >= 0 && (v & 0x1800)) {
		product--;
		v = amp_read(a, 0xf4);
		if (v >= 0 && (v & 0x8000)) {
			product--;
		}
	}
	v = amp_read(a, 0xf0);
	n_variant = v >= 0 && (v & 0x0200);
	v = amp_read(a, 0x06);
	version = v >= 0 ? v >> 8 : -1;
	amp_w(a, 0x0f, 0x5a6b);
	v = amp_read(a, 0xfb);
	key = (uint16_t)((v >= 0 ? v : 0) ^ 0x005a);
	amp_w(a, 0xa0, key);
	amp_w(a, 0xa1, 0x005a);
	if (product == 0x9864 && version == 0x30) {
		list = amp_9864;
		count = sizeof(amp_9864) / sizeof(amp_9864[0]);
	} else if (product == 0x9865 && version == 0x30 && !n_variant) {
		list = amp_9865_mn;
		count = sizeof(amp_9865_mn) / sizeof(amp_9865_mn[0]);
	}
	say("amp: %s: TFA%x %s, version %#x: %s\n", amp_dev[d].name, product, n_variant ? "N" : "MN", version,
	    list ? "the driver's settings for it" : "a variant the driver has no settings for: none applied");
	for (unsigned i = 0; i < count; i++) {
		amp_w(a, list[i].reg, list[i].val);
	}
	amp_update(a, 0x00, 0x0001, 0x0001);                   /* power down 1 */
	v = amp_poll_state(a, false);
	amp_update(a, 0x04, 0x0040, 0x0040);                   /* MANAOOSC 1 */
	amp_w(a, 0x48, 0x0000);
	amp_w(a, 0x44, 0xffff);
	amp_w(a, 0x48, 0x071e);
	for (unsigned i = 0; i < amp_cfg[d].count; i++) {
		amp_w(a, amp_cfg[d].regs[i].reg, amp_cfg[d].regs[i].val);
	}
	amp_w(a, 0x20, 0x6f91);
	amp_w(a, 0x21, amp_cfg[d].r21);
	amp_w(a, 0x22, amp_cfg[d].r22);
	amp_update(a, 0x58, 0x0002, 0x0002);                   /* H_MUTE 1 */
	amp_gain_fields(d);
	return true;
}

/* everything level B relies on, read back */
static bool
amp_check(unsigned d)
{
	unsigned a = amp_dev[d].addr;
	int32_t c0 = amp_read(a, 0x00), c1 = amp_read(a, 0x01), fs = amp_read(a, 0x02), st = amp_read(a, 0x12),
	    t0 = amp_read(a, 0x20), t1 = amp_read(a, 0x21), t2 = amp_read(a, 0x22), mute = amp_read(a, 0x58);
	bool ok = c0 >= 0 && (c0 & 1) && !(c0 & 0x8) && mute >= 0 && (mute & 2) && t0 == 0x6f91 && t1 == amp_cfg[d].r21 &&
	    t2 == amp_cfg[d].r22;

	say("amp: %s read back: DEVICE_CONTROL %#x (power down %u, amplifier %u), SYS_CONTROL1 %#x (MANSCONF %u), FS %#x "
	    "(rate code %u), STATUS2 %#x (state %u), TDM %#x %#x %#x, MISC %#x (mute %u): %s\n", amp_dev[d].name, c0, c0 & 1,
	    (c0 >> 3) & 1, c1, (c1 >> 2) & 1, fs, fs & 0xf, st, st & 0xf, t0, t1, t2, mute, (mute >> 1) & 1,
	    ok ? "POWERED DOWN, MUTED, TDM SET" : "NOT AS EXPECTED");
	return ok;
}

static void
amp_pins_report(const char *when)
{
	char line[400];
	int n = 0;

	line[0] = 0;
	for (unsigned i = 0; i < 6; i++) {
		n += snprintf(line + n, sizeof(line) - (size_t)n, " %s gpio%u %#x/%u;", amp_dev[i].name, amp_dev[i].reset,
		    rd(AMP_CTL(amp_dev[i].reset)), rd(AMP_IO(amp_dev[i].reset)) & 3);
	}
	say("amp: %s: resets:%s\n", when, line);
	say("amp: %s: i2c0 SDA gpio80 %#x/%u SCL gpio83 %#x/%u; i2c22 SDA gpio121 %#x/%u SCL gpio84 %#x/%u\n", when,
	    rd(AMP_CTL(80)), rd(AMP_IO(80)) & 3, rd(AMP_CTL(83)), rd(AMP_IO(83)) & 3, rd(AMP_CTL(121)), rd(AMP_IO(121)) & 3,
	    rd(AMP_CTL(84)), rd(AMP_IO(84)) & 3);
}

static void
iceamp_thread(void *parameter, __unused wait_result_t result)
{
	uint32_t level = (uint32_t)(uintptr_t)parameter, found = 0, ready = 0, verbose = 1;

	PE_parse_boot_argn("iceamp_log", &verbose, sizeof(verbose));
	amp_log_writes = verbose != 0;
	amp_clock();
	sleep_ms(4000);
	amp_tlmm = ml_io_map(AMP_TLMM_PHYS, AMP_TLMM_SIZE);
	if (amp_tlmm == 0) {
		say("amp: TLMM not mapped\n");
		amp_thread_busy = false;
		return;
	}
	say("amp: level %u (%s), I2C by hand at about %u kHz\n", level, level >= 2 ? "init, left powered down and muted" :
	    "read only", amp_khz);
	amp_pins_report("as found");
	for (unsigned b = 0; b < 2; b++) {
		uint32_t found_sda = rd(AMP_CTL(amp_bus[b].sda)), found_scl = rd(AMP_CTL(amp_bus[b].scl));

		amp_sda = amp_bus[b].sda;
		amp_scl = amp_bus[b].scl;
		amp_pin_gpio(amp_sda);
		amp_pin_gpio(amp_scl);
		delay_for_interval(10, NSEC_PER_USEC);
		say("amp: %s released: SDA %u SCL %u (both 1 = idle, pulled up)\n", amp_bus[b].bus, amp_level(amp_sda),
		    amp_level(amp_scl));
		if (amp_level(amp_sda) && amp_level(amp_scl)) {
			for (unsigned d = 0; d < 6; d++) {
				int32_t product, control, sys1, status2;

				if (amp_dev[d].bus != b) {
					continue;
				}
				product = amp_read(amp_dev[d].addr, 0x03);
				control = amp_read(amp_dev[d].addr, 0x00);
				sys1 = amp_read(amp_dev[d].addr, 0x01);
				status2 = amp_read(amp_dev[d].addr, 0x12);
				if (product < 0) {
					say("amp: %s (%s %#x): NO ANSWER\n", amp_dev[d].name, amp_bus[b].bus, amp_dev[d].addr);
					continue;
				}
				found++;
				say("amp: %s (%s %#x): PRODUCT %#x%s, DEVICE_CONTROL %#x (power down %u, amplifier %u), "
				    "SYS_CONTROL1 %#x (MANSCONF %u), STATUS2 %#x (manager state %u)\n", amp_dev[d].name,
				    amp_bus[b].bus, amp_dev[d].addr, product, product == 0x9866 ? " (TFA9866 family, as tfa9865_init)" :
				    "", control, control >= 0 ? control & 1 : 9, control >= 0 ? (control >> 3) & 1 : 9, sys1,
				    sys1 >= 0 ? (sys1 >> 2) & 1 : 9, status2, status2 >= 0 ? status2 & 0xf : 99);
				if (level >= 2 && amp_init(d) && amp_check(d)) {
					ready++;
				}
			}
		} else {
			say("amp: %s is not idle: nothing sent on it\n", amp_bus[b].bus);
		}
		wr(AMP_CTL(amp_bus[b].sda), found_sda);
		wr(AMP_CTL(amp_bus[b].scl), found_scl);
		settle();
	}
	amp_pins_report("given back");
	say("amp: level %u done: %u of 6 amplifiers answer%s", level, found, level >= 2 ? "" : "\n");
	if (level >= 2) {
		say(", %u of 6 INITIALISED, POWERED DOWN AND MUTED; %u register writes, %u not acknowledged\n", ready,
		    amp_writes, amp_write_fails);
	}
	amp_thread_busy = false;
}

/*
 * ---- Audio level D (boot-arg icetone=1, OFF by default): a 440 Hz tone for 1 s at -40 dBFS ------------------------
 * Only together with iceaudio=1 and icesmmu=1 in the same run (C2's SMMU write is the owner's gate): refused otherwise,
 * and refused if the amplifiers do not all initialise, C2's setup refuses, or the DSP does not map C2's buffer.
 * The stream graph = the topology's MultiMedia1 (OnePlus-Pad4.m4 STREAM_SG_PCM_ADD with
 * subgraph-stream-vol-playback-capped.m4; m4-expanded: stream0):
 *   sub-graph 0x4001 (perf low latency 2, direction RX 2, scenario playback 1), container 0x4001 (GC 0x0B001001,
 *   position stream, stack 8192, ADSP); WR_SHARED_MEM_EP 0x07001000 iid 0x6001 (0 in / 1 out) -> PCM_DEC 0x07001005
 *   24578 -> PCM_CNV 0x07001003 24579 -> VOL_CTRL 0x0700101B 24580 -> MFC 0x07001015 24581 -> DATA_LOGGING 0x0700101A
 *   24582 (code 0x19af, tap 1, mode 0), each output port 1 -> the next one's input port 2; the FE-BE route
 *   (topology.c audioreach_connect_sub_graphs): LOG 24582:1 -> the back end's MFC 0x6062:2.
 * The roles as Linux's q6apm-dai.c prepare / q6apm.c / audioreach.c: GRAPH_OPEN (audioreach_alloc_graph_pkt); media
 * formats in the container's order (q6apm_graph_media_format_pcm: PCM_DEC / PCM_CNV PARAM_ID_PCM_OUTPUT_FORMAT_CFG
 * 16 bit, interleaved 1 / deinterleaved unpacked 3, 2 ch FL FR; VOL_CTRL nothing; MFC PARAM_ID_MFC_OUTPUT_MEDIA_FORMAT
 * 48 kHz / 16 bit / 2 ch; LOG module enable + PARAM_ID_DATA_LOGGING_CONFIG); the shared-memory endpoint's
 * PARAM_ID_MEDIA_FORMAT (q6apm_graph_media_format_shmem: APM_CMD_SET_CFG from the graph's GPR port to module 0x6001);
 * the volume as the topology's kcontrol does it (audioreach_gain_set_vol_ctrl: PARAM_ID_VOL_CTRL_MASTER_GAIN, Q13,
 * 8192 = 0 dB = VOL_CTRL_MAX, the topology's cap); GRAPH_PREPARE, GRAPH_START; the data as q6apm_write_async
 * (DATA_CMD_WR_SH_MEM_EP_DATA_BUFFER_V2 from the graph's port to 0x6001: IOVA, C2's map handle, size, flags
 * NO_TIMESTAMP 0xff00, token = buffer | size << 16), in 4 KB pieces of C2's 64 KB buffer (16 slots, at most 12
 * queued), a slot re-filled only after its "done" (DATA_CMD_RSP_WR_SH_MEM_EP_DATA_BUFFER_DONE_V2).
 * The tone: 440 Hz at 48 kHz (11 cycles every 1200 samples, from a quarter-wave table), 48000 frames x 2 ch x 16 bit =
 * 192000 bytes (47 pieces), amplitude icetone_amp (327, the most allowed) of 32767 = -40.02 dBFS; HARD GUARD: above 327
 * (-40 dBFS = 327.67) the level refuses, and every piece's peak is checked before it is sent; 10 ms fades in and out.
 * The amplifiers, all six, in tfa9865.c's DAPM order: first initialised and left powered down + muted (level B,
 * amp_init); with the back end running silence and the stream graph started: power down 0 (POWER), MANSCONF 1 (its
 * POST_PMU), amplifier 1 (AMP), H_MUTE 0 (mute_stream); after the tone (+ 60 ms for the DSP's pipeline): H_MUTE 1,
 * amplifier 0, MANSCONF 0 (PRE_PMD), power down 1 -- then the stream graph stopped and closed, the back end stopped
 * and closed, the clock released, the pins given back (C1), the buffer unmapped and the SMMU put back (C2). The
 * amplifiers' own gain: the board's values from tfa9865.c's lists (not a field the driver knows), unchanged.
 * icetone=2: Linux's order instead (the stream graph opened before the back end, the FE-BE connection in the back
 * end's GRAPH_OPEN, as topology.c does) -- the fallback if the DSP refuses the connection in the stream's GRAPH_OPEN.
 */
#define TONE_SG                 0x4001u
#define TONE_CONT               0x4001u
#define TONE_IID_WRSH           0x6001u
#define TONE_IID_DEC            24578u
#define TONE_IID_CNV            24579u
#define TONE_IID_VOL            24580u
#define TONE_IID_MFC            24581u
#define TONE_PORT               0x10000001u     /* our graph's GPR port (apr.c gpr_alloc_port: GPR_DYNAMIC_PORT_START) */
#define TONE_RATE               48000u
#define TONE_FRAMES             48000u          /* 1 s */
#define TONE_BYTES              (TONE_FRAMES * 4u)
#define TONE_PIECE              4096u
#define TONE_SLOTS              (C2_BUF_SIZE / TONE_PIECE)
#define TONE_AHEAD              12u
#define TONE_FADE               480u            /* 10 ms */
#define TONE_AMP_MAX            327             /* 20 log10(327 / 32767) = -40.02 dBFS; 328 would be -39.99 */
#define TONE_VOL                8192u           /* Q13: 0 dB */
#define TONE_VOL_MAX            8192u           /* the topology's VOL_CTRL_MAX */
#define DATA_CMD_WR_SH_V2       0x0400100Au
#define TONE_NO_TIMESTAMP       0xff00u         /* q6apm.h NO_TIMESTAMP, as q6apm-dai.c passes it */

/* round(32767 sin(pi/2 k/300)), k = 0..300 */
static const int16_t tone_q[301] = {
	0, 172, 343, 515, 686, 858, 1029, 1201, 1372, 1544, 1715, 1886, 2057, 2229, 2400,
	2571, 2742, 2913, 3084, 3254, 3425, 3596, 3766, 3937, 4107, 4277, 4447, 4617, 4787, 4956,
	5126, 5295, 5465, 5634, 5803, 5971, 6140, 6308, 6477, 6645, 6813, 6980, 7148, 7315, 7482,
	7649, 7816, 7983, 8149, 8315, 8481, 8646, 8812, 8977, 9142, 9306, 9471, 9635, 9799, 9962,
	10126, 10289, 10451, 10614, 10776, 10938, 11099, 11261, 11422, 11582, 11743, 11903, 12062, 12222, 12381,
	12539, 12698, 12856, 13013, 13171, 13328, 13484, 13640, 13796, 13952, 14107, 14261, 14415, 14569, 14723,
	14876, 15029, 15181, 15333, 15484, 15635, 15786, 15936, 16085, 16235, 16384, 16532, 16680, 16827, 16974,
	17121, 17267, 17412, 17557, 17702, 17846, 17990, 18133, 18276, 18418, 18559, 18701, 18841, 18981, 19121,
	19260, 19398, 19537, 19674, 19811, 19947, 20083, 20218, 20353, 20487, 20621, 20754, 20886, 21018, 21150,
	21280, 21411, 21540, 21669, 21798, 21925, 22053, 22179, 22305, 22431, 22555, 22679, 22803, 22926, 23048,
	23170, 23291, 23411, 23531, 23650, 23768, 23886, 24003, 24120, 24235, 24351, 24465, 24579, 24692, 24804,
	24916, 25027, 25138, 25247, 25356, 25465, 25572, 25679, 25785, 25891, 25996, 26100, 26203, 26306, 26408,
	26509, 26610, 26709, 26808, 26907, 27004, 27101, 27197, 27292, 27387, 27481, 27574, 27666, 27758, 27848,
	27938, 28028, 28116, 28204, 28291, 28377, 28462, 28547, 28631, 28714, 28796, 28878, 28958, 29038, 29117,
	29196, 29273, 29350, 29426, 29501, 29575, 29648, 29721, 29793, 29864, 29934, 30004, 30072, 30140, 30207,
	30273, 30338, 30402, 30466, 30529, 30591, 30652, 30712, 30771, 30830, 30888, 30944, 31000, 31056, 31110,
	31163, 31216, 31268, 31318, 31368, 31418, 31466, 31513, 31560, 31606, 31650, 31694, 31738, 31780, 31821,
	31862, 31901, 31940, 31978, 32015, 32051, 32086, 32121, 32154, 32187, 32218, 32249, 32279, 32308, 32336,
	32364, 32390, 32415, 32440, 32464, 32487, 32509, 32530, 32550, 32569, 32587, 32605, 32622, 32637, 32652,
	32666, 32679, 32691, 32702, 32713, 32722, 32731, 32738, 32745, 32751, 32756, 32760, 32763, 32765, 32767,
	32767,
};

static int32_t tone_amp = TONE_AMP_MAX;
static uint32_t tone_handle;
/*
 * icetone_stage (ipad17j, kernel 11d43369, hung the whole SoC -- the loader's core 0 too -- with no log; 17g, the same
 * path where 0x34 never came up and no sample was sent, did not): the tone in three stages, so runs can bisect it.
 *   1  the amplifiers only: level B (prepare), then up (power down 0, MANSCONF 1, amplifier 1, H_MUTE 0) for 200 ms
 *      and down again -- no SMMU write, no stream graph, no back end, no TDM clock (the amplifiers' manager just
 *      waits for a clock);
 *   2  + C2 set up and the buffer mapped at the DSP, the back end (C1) and the stream graph started with NO sample
 *      sent (the DSP plays zeros from its own side), the amplifiers up for 1 s with the TDM running, then down, the
 *      graph closed, C2 put back -- what 17g did for four amplifiers;
 *   3  + the samples (the full tone, the default: 17j's path).
 * In stage 3 bank 7's FSR is read before every piece: at the first fault no further piece is sent.
 */
static uint32_t tone_stage = 3;
static uint32_t c2_fsr_found;           /* bank 7's FSR right after the DSP mapped the buffer (17f/g/i: a steady 0x400) */
static bool tone_fe_opened, tone_fe_started;

/* sample n of the tone (both channels the same) */
static int32_t
tone_sample(uint32_t n)
{
	uint32_t k = (n * 11u) % 1200u;         /* 440 / 48000 = 11 / 1200 of a cycle per sample */
	int32_t q, v;

	q = k <= 300 ? tone_q[k] : k <= 600 ? tone_q[600 - k] : k <= 900 ? -tone_q[k - 600] : -tone_q[1200 - k];
	v = (int32_t)(((int64_t)q * tone_amp + (q >= 0 ? 16383 : -16383)) / 32767);
	if (n < TONE_FADE) {
		v = v * (int32_t)n / (int32_t)TONE_FADE;
	} else if (n >= TONE_FRAMES - TONE_FADE) {
		v = v * (int32_t)(TONE_FRAMES - 1 - n) / (int32_t)TONE_FADE;
	}
	return v;
}

/*
 * A3 iceaud_heal at the next stream open (here, that is every tone_fe_open: tone_play's and audio_c1's tone==2
 * first open): (a) the existing undo first (tone_fe_close: GRAPH_STOP if started, then GRAPH_CLOSE; a no-op if
 * the graph is not open), (b) the amps re-probed with the existing tone_amps_prepare (amp_init + amp_check on
 * all six), (c) the rebuild is tone_fe_open's own GRAPH_OPEN below (the caller then runs tone_fe_start as
 * today). At most 3 attempts in a minute (iceaud_heal_tries, now_us): past the cap, do nothing (as today).
 */
static bool
iceaud_heal_before_open(struct gchan *apps)
{
	uint64_t now;
	unsigned tries = 0;

	if (!iceaud_heal_on() || iceaud_heal_state != ICEAUD_HEAL_LOST) {
		return true;	/* READY, or iceaud_heal=0: as today */
	}
	now = now_us();
	for (unsigned i = 0; i < 3; i++) {
		if (iceaud_heal_tries[i] != 0 && now >= iceaud_heal_tries[i] &&
		    now - iceaud_heal_tries[i] < 60000000ull) {
			tries++;
		}
	}
	if (tries >= 3) {
		say("iceaud_heal: cap reached\n");
		return true;
	}
	iceaud_heal_tries[iceaud_heal_try_head] = now;
	iceaud_heal_try_head = (iceaud_heal_try_head + 1) % 3;
	tone_fe_close(apps);	/* (a) undo with the existing close path; no new GPR message */
	if (!tone_amps_prepare()) {	/* (b) re-probe all six TFA9865 */
		iceaud_heal_state = ICEAUD_HEAL_LOST;
		say("iceaud_heal: rebuild failed (amps)\n");
		return false;
	}
	iceaud_heal_state = ICEAUD_HEAL_UNDO;	/* (c) the GRAPH_OPEN below is the rebuild */
	return true;
}

static void
iceaud_heal_after_open(bool opened)
{
	if (iceaud_heal_state != ICEAUD_HEAL_UNDO) {
		return;
	}
	if (opened) {
		iceaud_heal_state = ICEAUD_HEAL_READY;
		say("iceaud_heal: rebuilt\n");
	} else {
		iceaud_heal_state = ICEAUD_HEAL_LOST;
		say("iceaud_heal: rebuild failed (graph-open)\n");
	}
}

/* the stream graph's GRAPH_OPEN (64 + 80 + 80 + 168 + 104 / 120 = 496 / 512 bytes) */
static bool
tone_fe_open(struct gchan *apps, bool fe_conn)
{
	static const uint32_t mods[6][4] = {    /* module id, instance id, input ports, output ports */
		{ 0x07001000u, TONE_IID_WRSH, 0, 1 }, { 0x07001005u, TONE_IID_DEC, 1, 1 }, { 0x07001003u, TONE_IID_CNV, 1, 1 },
		{ 0x0700101Bu, TONE_IID_VOL, 1, 1 }, { AU_MOD_MFC, TONE_IID_MFC, 1, 1 }, { AU_MOD_LOG, TONE_IID_LOG, 1, 1 },
	};
	uint8_t b[560], *o = b;
	uint32_t nconn = fe_conn ? 6 : 5, mc = (20 + nconn * 16 + 7) & ~7u;

	if (!iceaud_heal_before_open(apps)) {	/* A3: undo + amp re-probe failed (see its line) */
		return false;
	}
	bzero(b, sizeof(b));
	au_param(&o, APM_IID, 0x08001001, 64 - 16);                    /* sub-graph */
	au_put(&o, 1);
	au_put(&o, TONE_SG); au_put(&o, 3);
	au_put(&o, 0x0800100E); au_put(&o, 4); au_put(&o, AU_PERF_LOW_LATENCY);
	au_put(&o, 0x0800100F); au_put(&o, 4); au_put(&o, 2);          /* direction RX */
	au_put(&o, 0x08001010); au_put(&o, 4); au_put(&o, 1);          /* scenario: playback */
	au_param(&o, APM_IID, 0x08001000, 80 - 16);                    /* container */
	au_put(&o, 1);
	au_put(&o, TONE_CONT); au_put(&o, 4);
	au_put(&o, 0x08001011); au_put(&o, 8); au_put(&o, 1); au_put(&o, AU_CONT_TYPE_GC);
	au_put(&o, 0x08001012); au_put(&o, 4); au_put(&o, 1);                          /* graph position: stream */
	au_put(&o, 0x08001013); au_put(&o, 4); au_put(&o, 8192);                       /* stack size */
	au_put(&o, 0x08001014); au_put(&o, 4); au_put(&o, 2);                          /* processor domain: ADSP */
	au_param(&o, APM_IID, 0x08001002, 80 - 16);                    /* module list: 20 + 12 + 6 x 8 */
	au_put(&o, 1);
	au_put(&o, TONE_SG); au_put(&o, TONE_CONT); au_put(&o, 6);
	for (unsigned i = 0; i < 6; i++) {
		au_put(&o, mods[i][0]); au_put(&o, mods[i][1]);
	}
	au_param(&o, APM_IID, 0x08001003, 168 - 16);                   /* module properties: 20 + 6 x 24, aligned */
	au_put(&o, 6);
	for (unsigned i = 0; i < 6; i++) {
		au_put(&o, mods[i][1]); au_put(&o, 1); au_put(&o, 0x08001015); au_put(&o, 8); au_put(&o, mods[i][2]);
		au_put(&o, mods[i][3]);
	}
	au_put(&o, 0);
	au_param(&o, APM_IID, 0x08001004, mc - 16);                    /* connections */
	au_put(&o, nconn);
	for (unsigned i = 0; i < 5; i++) {
		au_put(&o, mods[i][1]); au_put(&o, 1); au_put(&o, mods[i + 1][1]); au_put(&o, 2);
	}
	if (fe_conn) {
		au_put(&o, TONE_IID_LOG); au_put(&o, 1); au_put(&o, AU_IID_MFC); au_put(&o, 2);
	}
	o = b + 64 + 80 + 80 + 168 + mc;
	tone_fe_opened = gpr_call(apps, APM_IID, APM_CMD_GRAPH_OPEN_, b, (uint32_t)(o - b), 0xffffffffu, fe_conn ?
	    "APM: stream GRAPH_OPEN sub-graph 0x4001 (6 modules) + the FE-BE connection LOG 24582:1 -> MFC 0x6062:2" :
	    "APM: stream GRAPH_OPEN sub-graph 0x4001 (6 modules)") == 0;
	iceaud_heal_after_open(tone_fe_opened);	/* A3: READY + "rebuilt", or LOST + "rebuild failed" */
	return tone_fe_opened;
}

/* the stream's graph stopped; it stays open. True: it does not run */
static bool
tone_fe_stop(struct gchan *apps)
{
	uint8_t b[32];
	const uint32_t n = au_mgmt(b, TONE_SG);

	tone_fe_started = tone_fe_started &&
	    gpr_call(apps, APM_IID, APM_CMD_GRAPH_STOP_, b, n, 0xffffffffu, "APM: stream GRAPH_STOP sub-graph 0x4001") != 0;
	return !tone_fe_started;
}

static void
tone_fe_close(struct gchan *apps)
{
	uint8_t b[32];
	uint32_t n;

	if (!tone_fe_opened) {
		return;
	}
	(void)tone_fe_stop(apps);
	n = au_mgmt(b, TONE_SG);
	(void)gpr_call(apps, APM_IID, APM_CMD_GRAPH_CLOSE_, b, n, 0xffffffffu, "APM: stream GRAPH_CLOSE sub-graph 0x4001");
	tone_fe_opened = tone_fe_started = false;
}

/* media formats (q6apm_graph_media_format_pcm, then _shmem), the volume, PREPARE, START */
static bool
tone_fe_start(struct gchan *apps)
{
	uint8_t b[64], *o;
	bool ok = true;
	uint32_t n;

	for (unsigned k = 0; k < 2 && ok; k++) {        /* PCM decoder (interleaved), PCM converter (deinterleaved unpacked) */
		bzero(b, sizeof(b));
		o = b;
		au_param(&o, k ? TONE_IID_CNV : TONE_IID_DEC, 0x08001008, 48 - 16);
		au_put(&o, 1); au_put(&o, 0x09001000); au_put(&o, 20);  /* fixed point, PCM, payload_pcm_output_format_cfg + 2 */
		au_put16(&o, 16); au_put16(&o, 1); au_put16(&o, 16); au_put16(&o, 15);   /* width, LSB aligned, bits, Q15 */
		au_put16(&o, 1); au_put16(&o, k ? 3 : 1); au_put16(&o, 0); au_put16(&o, 2); /* LE, interleave, -, 2 ch */
		*o++ = 1;
		*o++ = 2;                                                /* FL FR */
		ok = gpr_call(apps, APM_IID, APM_CMD_SET_CFG_, b, 48, 0xffffffffu, k ?
		    "APM: stream PCM converter 24579: 16 bit, 2 ch FL FR, deinterleaved unpacked" :
		    "APM: stream PCM decoder 24578: 16 bit, 2 ch FL FR, interleaved") == 0;
	}
	if (ok) {
		o = b;
		au_param(&o, TONE_IID_MFC, 0x08001024, 12);
		au_put(&o, TONE_RATE); au_put16(&o, 16); au_put16(&o, 2); au_put16(&o, 1); au_put16(&o, 2);
		ok = gpr_call(apps, APM_IID, APM_CMD_SET_CFG_, b, 28, 0xffffffffu,
		    "APM: stream MFC 24581 output 48 kHz / 16 bit / 2 ch FL FR") == 0;
	}
	if (ok) {
		o = b;
		au_param(&o, TONE_IID_LOG, 0x08001026, 4);
		au_put(&o, 1);
		ok = gpr_call(apps, APM_IID, APM_CMD_SET_CFG_, b, 20, 0xffffffffu, "APM: stream LOG 24582 enabled") == 0;
	}
	if (ok) {
		o = b;
		au_param(&o, TONE_IID_LOG, 0x08001031, 12);
		au_put(&o, 0x19af); au_put(&o, 1); au_put(&o, 0);
		ok = gpr_call(apps, APM_IID, APM_CMD_SET_CFG_, b, 28, 0xffffffffu, "APM: stream LOG code 0x19af tap 1") == 0;
	}
	if (ok) {               /* the shared-memory endpoint, from the graph's port to the module (audioreach_shmem_...) */
		bzero(b, sizeof(b));
		o = b;
		au_param(&o, TONE_IID_WRSH, 0x0800100C, 48 - 16);
		au_put(&o, 1); au_put(&o, 0x09001000); au_put(&o, 48 - 12);   /* (Linux: payload_size - sizeof(header)) */
		au_put(&o, TONE_RATE);
		au_put16(&o, 16); au_put16(&o, 1); au_put16(&o, 16); au_put16(&o, 15); au_put16(&o, 1); au_put16(&o, 2);
		*o++ = 1;
		*o++ = 2;
		ok = gpr_call2(apps, TONE_PORT, TONE_IID_WRSH, APM_CMD_SET_CFG_, b, 48, 0xffffffffu,
		    "APM: stream WR_SHARED_MEM_EP 0x6001 media format 48 kHz / 16 bit / 2 ch FL FR") == 0;
	}
	if (ok) {               /* the volume: audioreach_gain_set_vol_ctrl, never above the topology's cap */
		o = b;
		au_param(&o, TONE_IID_VOL, 0x08001035, 4);
		au_put16(&o, (uint16_t)LESSER(TONE_VOL, TONE_VOL_MAX)); au_put16(&o, 0);
		ok = gpr_call(apps, APM_IID, APM_CMD_SET_CFG_, b, 20, 0xffffffffu,
		    "APM: stream volume 24580 master gain 8192 (Q13 = 0 dB, the topology's cap)") == 0;
	}
	if (ok) {
		n = au_mgmt(b, TONE_SG);
		ok = gpr_call(apps, APM_IID, APM_CMD_GRAPH_PREPARE_, b, n, 0xffffffffu, "APM: stream GRAPH_PREPARE") == 0;
	}
	if (ok) {
		n = au_mgmt(b, TONE_SG);
		ok = gpr_call(apps, APM_IID, APM_CMD_GRAPH_START_, b, n, 0xffffffffu, "APM: stream GRAPH_START") == 0;
		tone_fe_started = ok;
	}
	return ok;
}

/* one 4 KB piece to the WR_SHARED_MEM_EP (q6apm_write_async: header + apm_data_cmd_wr_sh_mem_ep_data_buffer_v2) */
static bool
tone_send(struct gchan *apps, uint32_t slot, uint32_t len)
{
	uint32_t w[17];
	uint64_t iova = C2_DSP_ADDR + (uint64_t)slot * TONE_PIECE;   /* tagged as q6apm_write_async's ab->phys */

	bzero(w, sizeof(w));
	w[0] = 0 | 6u << 4 | (uint32_t)sizeof(w) << 8;
	w[1] = GPR_DOMAIN_ADSP | GPR_DOMAIN_APPS << 8;
	w[2] = TONE_PORT;
	w[3] = TONE_IID_WRSH;
	w[4] = slot | len << 16;                /* token: buffer index | size << APM_WRITE_TOKEN_LEN_SHIFT */
	w[5] = DATA_CMD_WR_SH_V2;
	w[6] = (uint32_t)iova;
	w[7] = (uint32_t)(iova >> 32);
	w[8] = tone_handle;
	w[9] = len;
	w[12] = TONE_NO_TIMESTAMP;              /* (timestamps 0, no metadata buffer) */
	return g_tx_data(apps, w, sizeof(w));
}

/*
 * ---- DPA2 (kit2-dpa2, 02 Dec 2026): the first sound on the TV, a kernel tone through DISPLAY_PORT_RX_0 ---------------------
 * Word: icedpa bit 0x20 (absent: one PE_parse_boot_argn at the sound service's start, nothing else; the speakers' slots and
 * look-ahead exactly as before). hakios_iceland_dp.c sets hakios_iceland_dpt_go (the seconds) once its audio engine runs
 * (S3's link up, the DPU's stream on, the SDPs set: icedpa 0x08) and clears it before every engine off / link change; this
 * side, inside the sound service's loop (snd_service: the thread that owns GLINK / GPR), answers in
 * hakios_iceland_dpt_state: 1 opening, 2 playing, 3 closing, 4 closed, 5 failed (whatever was opened closed again).
 * The graphs are the topology's (audioreach-topology OnePlus-Pad4.m4:43-44, 101-105, 113 / 118, BSD-3-Clause; Linaro's
 * subgraph-stream-vol-playback.m4 and subgraph-device-display-port-playback.m4), built by hand as the speakers' are:
 *   back end  SG / container 0x4010: LOG 0x60B0 (code 0x19ab) -> DISPLAY_PORT_SINK 0x07001069 at 0x60B1; the sink's three
 *             params in one SET_CFG as Linux's audioreach_display_port_set_media_format (a2e1ea44 audioreach.c:671-726,
 *             audioreach.h:656-676, GPL: facts only): HW_EP_MF_CFG 0x08001017 {48000, 16, 2, fixed point},
 *             FRAME_SIZE_FACTOR 0x08001018 {1}, DISPLAY_PORT_INTF_CFG 0x08001154 {channel allocation 0 (2 ch), mst 0,
 *             dptx 0 (DISPLAY_PORT_RX_0, q6apm-lpass-dais.c:167-179)}
 *   stream    MultiMedia6, SG / container 0x400b: WR_SH 0x60A0 -> PCM DEC 0x60A1 -> PCM CNV 0x60A2 -> VOL 0x60A3 -> MFC
 *             0x60A4 -> LOG 0x60A5 (code 0x19af), its GRAPH_OPEN carrying the FE-BE connection LOG 0x60A5:1 -> LOG 0x60B0:2
 *             (the speakers' handover order: the back end opened and started first, tone_fe_open's form); its own GPR
 *             port DPT_PORT (0x10000002) for the WR_SHARED_MEM_EP's media format and data, its dones counted apart (gpr_rx)
 *   buffer    C2's mapped 64 KiB (one map handle, as the speakers'): slots 10..15 for the DP stream, 6 pieces ahead (128 ms);
 *             with the word the speakers keep slots 0..9 and 10 ahead (12 of 16 before)
 * Sheng (cd89265 ShengGpr.c / ShengAudioReach.c, BSD-2-Clause-Patent) has no DP sink; its GPR matches an answer by the
 * reversed ports (ShengGpr.c:69) and builds graph-open payloads with out port 1 / in port 2 (ShengAudioReach.c:39-40), as
 * ours. tb323fu (same SoC, GPL: facts only): 0077 the DSP's answers up to 1024 B -- our intents are G_INTENT_SIZE 1024; 0075 /
 * 0076 the reply comes to the sender's port and the receive path must be wired first -- gpr_rx is wired at level 10, long
 * before the service, and each graph's commands go from its own port. yzddmr6 ErhaiAudio (BSD): graphs open and close at
 * run time, the ADSP is never stopped, the TDM PRM vote held (KIT3 G1). RULES kept here: NO PRM message at all for the DP path
 * (Linux votes no clock for it; nothing to release), never an ADSP stop or restart; the graphs stop and close only (stream
 * first, then the back end), always before icedp's engine goes off. The tone: 440 Hz, -20 dBFS (3277 of 32767, whatever
 * icesnd_loud says: the TV's volume is the owner's), 1 s on / 1 s off with 10 ms fades, 48 kHz 2 ch 16 bit.
 */
extern volatile uint32_t hakios_iceland_dpt_go, hakios_iceland_dpt_state;      /* hakios_iceland_dp.c */
#define DPT_SG                  0x400bu
#define DPT_IID_WRSH            0x60A0u
#define DPT_IID_DEC             0x60A1u
#define DPT_IID_CNV             0x60A2u
#define DPT_IID_VOL             0x60A3u
#define DPT_IID_MFC             0x60A4u
#define DPT_IID_LOG             0x60A5u
#define DPT_BE_SG               0x4010u
#define DPT_IID_BLOG            0x60B0u
#define DPT_IID_SINK            0x60B1u
#define DPT_MOD_SINK            0x07001069u
#define DPT_SLOT0               10u
#define DPT_SLOTS               6u
#define DPT_AMP                 3277            /* 20 log10(3277 / 32767) = -20.00 dBFS */
static uint32_t dpt_word;               /* icedpa & 0x20, read at the service's start (DPA3: & 0x60) */
static bool dpd_on;                     /* DPA3: icedpa 0x40, macOS's DisplayPort device feeds the DP stream (dpd_*) */
static uint32_t dpt_secs, dpt_sent, dpt_done, dpt_bad_seen;
static uint64_t dpt_frames, dpt_t0, dpt_prog;
static bool dpt_be_open, dpt_be_run, dpt_fe_open, dpt_fe_run;

static void
dpt_set(uint32_t s)
{
	__asm__ volatile ("dmb ish" ::: "memory");
	hakios_iceland_dpt_state = s;
	__asm__ volatile ("dmb ish" ::: "memory");
}

/* the stream graph's GRAPH_OPEN with the FE-BE connection (tone_fe_open's form: 64 + 80 + 80 + 168 + 120 = 512 bytes) */
static bool
dpt_fe_open_graph(struct gchan *apps)
{
	static const uint32_t mods[6][4] = {    /* module id, instance id, input ports, output ports */
		{ 0x07001000u, DPT_IID_WRSH, 0, 1 }, { 0x07001005u, DPT_IID_DEC, 1, 1 }, { 0x07001003u, DPT_IID_CNV, 1, 1 },
		{ 0x0700101Bu, DPT_IID_VOL, 1, 1 }, { AU_MOD_MFC, DPT_IID_MFC, 1, 1 }, { AU_MOD_LOG, DPT_IID_LOG, 1, 1 },
	};
	uint8_t b[560], *o = b;
	uint32_t mc = (20 + 6 * 16 + 7) & ~7u;

	bzero(b, sizeof(b));
	au_param(&o, APM_IID, 0x08001001, 64 - 16);                    /* sub-graph */
	au_put(&o, 1);
	au_put(&o, DPT_SG); au_put(&o, 3);
	au_put(&o, 0x0800100E); au_put(&o, 4); au_put(&o, AU_PERF_LOW_LATENCY);
	au_put(&o, 0x0800100F); au_put(&o, 4); au_put(&o, 2);          /* direction RX */
	au_put(&o, 0x08001010); au_put(&o, 4); au_put(&o, 1);          /* scenario: playback */
	au_param(&o, APM_IID, 0x08001000, 80 - 16);                    /* container */
	au_put(&o, 1);
	au_put(&o, DPT_SG); au_put(&o, 4);
	au_put(&o, 0x08001011); au_put(&o, 8); au_put(&o, 1); au_put(&o, AU_CONT_TYPE_GC);
	au_put(&o, 0x08001012); au_put(&o, 4); au_put(&o, 1);                          /* graph position: stream */
	au_put(&o, 0x08001013); au_put(&o, 4); au_put(&o, 8192);                       /* stack size */
	au_put(&o, 0x08001014); au_put(&o, 4); au_put(&o, 2);                          /* processor domain: ADSP */
	au_param(&o, APM_IID, 0x08001002, 80 - 16);                    /* module list: 20 + 12 + 6 x 8 */
	au_put(&o, 1);
	au_put(&o, DPT_SG); au_put(&o, DPT_SG); au_put(&o, 6);
	for (unsigned i = 0; i < 6; i++) {
		au_put(&o, mods[i][0]); au_put(&o, mods[i][1]);
	}
	au_param(&o, APM_IID, 0x08001003, 168 - 16);                   /* module properties: 20 + 6 x 24, aligned */
	au_put(&o, 6);
	for (unsigned i = 0; i < 6; i++) {
		au_put(&o, mods[i][1]); au_put(&o, 1); au_put(&o, 0x08001015); au_put(&o, 8); au_put(&o, mods[i][2]);
		au_put(&o, mods[i][3]);
	}
	au_put(&o, 0);
	au_param(&o, APM_IID, 0x08001004, mc - 16);                    /* connections: 5 inside + the FE-BE one */
	au_put(&o, 6);
	for (unsigned i = 0; i < 5; i++) {
		au_put(&o, mods[i][1]); au_put(&o, 1); au_put(&o, mods[i + 1][1]); au_put(&o, 2);
	}
	au_put(&o, DPT_IID_LOG); au_put(&o, 1); au_put(&o, DPT_IID_BLOG); au_put(&o, 2);
	o = b + 64 + 80 + 80 + 168 + mc;
	dpt_fe_open = gpr_call(apps, APM_IID, APM_CMD_GRAPH_OPEN_, b, (uint32_t)(o - b), 0xffffffffu,
	    "DP: stream GRAPH_OPEN sub-graph 0x400b (MultiMedia6, 6 modules) + the FE-BE connection LOG 0x60A5:1 -> LOG 0x60B0:2") == 0;
	return dpt_fe_open;
}

/* the back end: GRAPH_OPEN (64 + 80 + 48 + 72 + 40 = 304 bytes), the LOG, the sink's three params, PREPARE, START */
static bool
dpt_be_up(struct gchan *apps)
{
	uint8_t b[320], *o = b;
	bool ok;
	uint32_t n;

	bzero(b, sizeof(b));
	au_param(&o, APM_IID, 0x08001001, 64 - 16);                    /* sub-graph */
	au_put(&o, 1);
	au_put(&o, DPT_BE_SG); au_put(&o, 3);
	au_put(&o, 0x0800100E); au_put(&o, 4); au_put(&o, AU_PERF_LOW_LATENCY);
	au_put(&o, 0x0800100F); au_put(&o, 4); au_put(&o, 1);          /* direction TX (a device) */
	au_put(&o, 0x08001010); au_put(&o, 4); au_put(&o, 1);          /* scenario: playback */
	au_param(&o, APM_IID, 0x08001000, 80 - 16);                    /* container */
	au_put(&o, 1);
	au_put(&o, DPT_BE_SG); au_put(&o, 4);
	au_put(&o, 0x08001011); au_put(&o, 8); au_put(&o, 1); au_put(&o, AU_CONT_TYPE_GC);
	au_put(&o, 0x08001012); au_put(&o, 4); au_put(&o, 1);                          /* graph position: stream (the m4's) */
	au_put(&o, 0x08001013); au_put(&o, 4); au_put(&o, 8192);                       /* stack size */
	au_put(&o, 0x08001014); au_put(&o, 4); au_put(&o, 2);                          /* processor domain: ADSP */
	au_param(&o, APM_IID, 0x08001002, 48 - 16);                    /* module list: 20 + 12 + 2 x 8 */
	au_put(&o, 1);
	au_put(&o, DPT_BE_SG); au_put(&o, DPT_BE_SG); au_put(&o, 2);
	au_put(&o, AU_MOD_LOG); au_put(&o, DPT_IID_BLOG);
	au_put(&o, DPT_MOD_SINK); au_put(&o, DPT_IID_SINK);
	au_param(&o, APM_IID, 0x08001003, 72 - 16);                    /* module properties: 20 + 2 x 24 = 68, aligned 72 */
	au_put(&o, 2);
	au_put(&o, DPT_IID_BLOG); au_put(&o, 1); au_put(&o, 0x08001015); au_put(&o, 8); au_put(&o, 1); au_put(&o, 1);
	au_put(&o, DPT_IID_SINK); au_put(&o, 1); au_put(&o, 0x08001015); au_put(&o, 8); au_put(&o, 1); au_put(&o, 0);
	au_put(&o, 0);
	au_param(&o, APM_IID, 0x08001004, 40 - 16);                    /* connections: 20 + 16 = 36, aligned 40 */
	au_put(&o, 1);
	au_put(&o, DPT_IID_BLOG); au_put(&o, 1); au_put(&o, DPT_IID_SINK); au_put(&o, 2);
	au_put(&o, 0);
	dpt_be_open = gpr_call(apps, APM_IID, APM_CMD_GRAPH_OPEN_, b, (uint32_t)(o - b), 0xffffffffu,
	    "DP: back end GRAPH_OPEN sub-graph 0x4010 (DISPLAY_PORT_RX_0: LOG 0x60B0 -> DISPLAY_PORT_SINK 0x60B1)") == 0;
	ok = dpt_be_open;
	if (ok) {
		o = b;
		au_param(&o, DPT_IID_BLOG, 0x08001026, 4);
		au_put(&o, 1);
		ok = gpr_call(apps, APM_IID, APM_CMD_SET_CFG_, b, 20, 0xffffffffu, "DP: back end LOG 0x60B0 enabled") == 0;
	}
	if (ok) {
		o = b;
		au_param(&o, DPT_IID_BLOG, 0x08001031, 12);
		au_put(&o, 0x19ab); au_put(&o, 1); au_put(&o, 0);
		ok = gpr_call(apps, APM_IID, APM_CMD_SET_CFG_, b, 28, 0xffffffffu, "DP: back end LOG code 0x19ab tap 1") == 0;
	}
	if (ok) {               /* the sink: hardware endpoint format (28 -> 32), frame size factor (20 -> 24), DP interface (28 -> 32) */
		bzero(b, 88);
		o = b;
		au_param(&o, DPT_IID_SINK, 0x08001017, 32 - 16);
		au_put(&o, 48000); au_put16(&o, 16); au_put16(&o, 2); au_put(&o, 1);
		o = b + 32;
		au_param(&o, DPT_IID_SINK, 0x08001018, 24 - 16);
		au_put(&o, 1);
		o = b + 56;
		au_param(&o, DPT_IID_SINK, 0x08001154, 32 - 16);
		au_put(&o, 0); au_put(&o, 0); au_put(&o, 0);
		ok = gpr_call(apps, APM_IID, APM_CMD_SET_CFG_, b, 88, 0xffffffffu,
		    "DP: DISPLAY_PORT_SINK 0x60B1: 48 kHz / 16 bit / 2 ch fixed point, frame size factor 1, channel allocation 0, mst 0, "
		    "dptx 0") == 0;
	}
	if (ok) {
		n = au_mgmt(b, DPT_BE_SG);
		ok = gpr_call(apps, APM_IID, APM_CMD_GRAPH_PREPARE_, b, n, 0xffffffffu, "DP: back end GRAPH_PREPARE") == 0;
	}
	if (ok) {
		n = au_mgmt(b, DPT_BE_SG);
		ok = gpr_call(apps, APM_IID, APM_CMD_GRAPH_START_, b, n, 0xffffffffu, "DP: back end GRAPH_START") == 0;
		dpt_be_run = ok;
	}
	return ok;
}

/* the stream: media formats, the volume, PREPARE, START (tone_fe_start's form with MultiMedia6's ids and DPT_PORT) */
static bool
dpt_fe_up(struct gchan *apps)
{
	uint8_t b[64], *o;
	bool ok = true;
	uint32_t n;

	for (unsigned k = 0; k < 2 && ok; k++) {        /* PCM decoder (interleaved), PCM converter (deinterleaved unpacked) */
		bzero(b, sizeof(b));
		o = b;
		au_param(&o, k ? DPT_IID_CNV : DPT_IID_DEC, 0x08001008, 48 - 16);
		au_put(&o, 1); au_put(&o, 0x09001000); au_put(&o, 20);
		au_put16(&o, 16); au_put16(&o, 1); au_put16(&o, 16); au_put16(&o, 15);
		au_put16(&o, 1); au_put16(&o, k ? 3 : 1); au_put16(&o, 0); au_put16(&o, 2);
		*o++ = 1;
		*o++ = 2;
		ok = gpr_call(apps, APM_IID, APM_CMD_SET_CFG_, b, 48, 0xffffffffu, k ?
		    "DP: stream PCM converter 0x60A2: 16 bit, 2 ch FL FR, deinterleaved unpacked" :
		    "DP: stream PCM decoder 0x60A1: 16 bit, 2 ch FL FR, interleaved") == 0;
	}
	if (ok) {
		o = b;
		au_param(&o, DPT_IID_MFC, 0x08001024, 12);
		au_put(&o, TONE_RATE); au_put16(&o, 16); au_put16(&o, 2); au_put16(&o, 1); au_put16(&o, 2);
		ok = gpr_call(apps, APM_IID, APM_CMD_SET_CFG_, b, 28, 0xffffffffu,
		    "DP: stream MFC 0x60A4 output 48 kHz / 16 bit / 2 ch FL FR") == 0;
	}
	if (ok) {
		o = b;
		au_param(&o, DPT_IID_LOG, 0x08001026, 4);
		au_put(&o, 1);
		ok = gpr_call(apps, APM_IID, APM_CMD_SET_CFG_, b, 20, 0xffffffffu, "DP: stream LOG 0x60A5 enabled") == 0;
	}
	if (ok) {
		o = b;
		au_param(&o, DPT_IID_LOG, 0x08001031, 12);
		au_put(&o, 0x19af); au_put(&o, 1); au_put(&o, 0);
		ok = gpr_call(apps, APM_IID, APM_CMD_SET_CFG_, b, 28, 0xffffffffu, "DP: stream LOG code 0x19af tap 1") == 0;
	}
	if (ok) {
		bzero(b, sizeof(b));
		o = b;
		au_param(&o, DPT_IID_WRSH, 0x0800100C, 48 - 16);
		au_put(&o, 1); au_put(&o, 0x09001000); au_put(&o, 48 - 12);
		au_put(&o, TONE_RATE);
		au_put16(&o, 16); au_put16(&o, 1); au_put16(&o, 16); au_put16(&o, 15); au_put16(&o, 1); au_put16(&o, 2);
		*o++ = 1;
		*o++ = 2;
		ok = gpr_call2(apps, DPT_PORT, DPT_IID_WRSH, APM_CMD_SET_CFG_, b, 48, 0xffffffffu,
		    "DP: stream WR_SHARED_MEM_EP 0x60A0 media format 48 kHz / 16 bit / 2 ch FL FR (from port 0x10000002)") == 0;
	}
	if (ok) {
		o = b;
		au_param(&o, DPT_IID_VOL, 0x08001035, 4);
		au_put16(&o, (uint16_t)TONE_VOL); au_put16(&o, 0);
		ok = gpr_call(apps, APM_IID, APM_CMD_SET_CFG_, b, 20, 0xffffffffu,
		    "DP: stream volume 0x60A3 master gain 8192 (Q13 = 0 dB)") == 0;
	}
	if (ok) {
		n = au_mgmt(b, DPT_SG);
		ok = gpr_call(apps, APM_IID, APM_CMD_GRAPH_PREPARE_, b, n, 0xffffffffu, "DP: stream GRAPH_PREPARE") == 0;
	}
	if (ok) {
		n = au_mgmt(b, DPT_SG);
		ok = gpr_call(apps, APM_IID, APM_CMD_GRAPH_START_, b, n, 0xffffffffu, "DP: stream GRAPH_START") == 0;
		dpt_fe_run = ok;
	}
	return ok;
}

/* everything opened closed again, the stream first (tone_fe_close's then C1's order); NO PRM message, no ADSP stop */
static void
dpt_down(struct gchan *apps, const char *why)
{
	uint8_t b[32];
	uint32_t n;

	if (dpt_fe_run) {
		n = au_mgmt(b, DPT_SG);
		(void)gpr_call(apps, APM_IID, APM_CMD_GRAPH_STOP_, b, n, 0xffffffffu, "DP: stream GRAPH_STOP sub-graph 0x400b");
	}
	if (dpt_fe_open) {
		n = au_mgmt(b, DPT_SG);
		(void)gpr_call(apps, APM_IID, APM_CMD_GRAPH_CLOSE_, b, n, 0xffffffffu, "DP: stream GRAPH_CLOSE sub-graph 0x400b");
	}
	if (dpt_be_run) {
		n = au_mgmt(b, DPT_BE_SG);
		(void)gpr_call(apps, APM_IID, APM_CMD_GRAPH_STOP_, b, n, 0xffffffffu, "DP: back end GRAPH_STOP sub-graph 0x4010");
	}
	if (dpt_be_open) {
		n = au_mgmt(b, DPT_BE_SG);
		(void)gpr_call(apps, APM_IID, APM_CMD_GRAPH_CLOSE_, b, n, 0xffffffffu, "DP: back end GRAPH_CLOSE sub-graph 0x4010");
	}
	say_if(!dpd_on || dpt_done_bad != 0, "%s: down (%s): %u pieces sent, %u done (%u status not 0), %llu frames, %llu ms since the "
	    "start; graphs %s; no PRM message, the ADSP untouched\n", dpd_on ? "DP dev" : "DP tone", why, dpt_sent, dpt_done,
	    dpt_done_bad, dpt_frames,
	    dpt_t0 ? (now_us() - dpt_t0) / 1000 : 0, dpt_fe_open || dpt_be_open ? "stopped and closed" : "none was open");
	dpt_fe_run = dpt_fe_open = dpt_be_run = dpt_be_open = false;
}

/* frame n of the DP tone: 440 Hz in the even seconds of the first dpt_secs, silence else; 10 ms fades */
static int16_t
dpt_sample(uint64_t n)
{
	uint64_t sec = n / TONE_RATE;
	uint32_t in = (uint32_t)(n % TONE_RATE), k = (uint32_t)((n * 11u) % 1200u);
	int32_t q, v;

	if ((sec & 1) || sec >= dpt_secs) {
		return 0;
	}
	q = k <= 300 ? tone_q[k] : k <= 600 ? tone_q[600 - k] : k <= 900 ? -tone_q[k - 600] : -tone_q[1200 - k];
	v = (int32_t)(((int64_t)q * DPT_AMP + (q >= 0 ? 16383 : -16383)) / 32767);
	if (in < TONE_FADE) {
		v = v * (int32_t)in / (int32_t)TONE_FADE;
	} else if (in >= TONE_RATE - TONE_FADE) {
		v = v * (int32_t)(TONE_RATE - 1 - in) / (int32_t)TONE_FADE;
	}
	return (int16_t)v;
}

/* one 4 KB piece to the DP stream's WR_SHARED_MEM_EP (tone_send's packet from DPT_PORT) */
static bool
dpt_send(struct gchan *apps, uint32_t slot)
{
	uint32_t w[17];
	uint64_t iova = C2_DSP_ADDR + (uint64_t)slot * TONE_PIECE;

	bzero(w, sizeof(w));
	w[0] = 0 | 6u << 4 | (uint32_t)sizeof(w) << 8;
	w[1] = GPR_DOMAIN_ADSP | GPR_DOMAIN_APPS << 8;
	w[2] = DPT_PORT;
	w[3] = DPT_IID_WRSH;
	w[4] = slot | TONE_PIECE << 16;
	w[5] = DATA_CMD_WR_SH_V2;
	w[6] = (uint32_t)iova;
	w[7] = (uint32_t)(iova >> 32);
	w[8] = tone_handle;
	w[9] = TONE_PIECE;
	w[12] = TONE_NO_TIMESTAMP;
	return g_tx_data(apps, w, sizeof(w));
}

static bool dpd_can_open(void);

/* true while the DP path wants the sound service's loop awake (a tone asked, opening, playing or closing) */
static bool
dpt_busy(void)
{
	uint32_t s = hakios_iceland_dpt_state;

	if (dpd_on) {           /* DPA3: busy while the stream is open, or while macOS plays to the device and the link allows */
		return s == 1 || s == 2 || s == 3 || (hakios_iceland_dpt_go != 0 && dpd_can_open());
	}
	return dpt_word != 0 && (s == 1 || s == 2 || s == 3 || (s == 0 && hakios_iceland_dpt_go != 0));
}

static void dpd_step(struct gchan *apps, bool ending);

/* one pass of the sound service's loop: start when asked, feed while playing, close when told or done; ENDING: the service
 * ends (its time, the run's end, GLINK broken): whatever runs is closed, nothing new starts */
static void
dpt_step(struct gchan *apps, bool ending)
{
	uint32_t s = hakios_iceland_dpt_state;

	if (dpt_word == 0) {
		return;
	}
	if (dpd_on) {
		dpd_step(apps, ending);         /* DPA3: macOS's device, not the tone */
		return;
	}
	if (s == 0 && hakios_iceland_dpt_go != 0 && !ending) {
		dpt_set(1);
		if (hakios_iceland_dpt_go == 0) {       /* icedp's stop crossed the start (dpt_stop's barrier pairs with ours) */
			dpt_set(0);
			return;
		}
		dpt_secs = LESSER(hakios_iceland_dpt_go, 120u);
		dpt_sent = dpt_done = dpt_bad_seen = 0;
		dpt_done_in = dpt_done_bad = 0;
		dpt_frames = 0;
		dpt_t0 = now_us();
		g_quiet = false;
		say("DP tone: icedp's engine runs: the DISPLAY_PORT_RX_0 graphs open now for %u s of 440 Hz (1 s on / 1 s off, "
		    "-20 dBFS); C2 slots %u-%u; no PRM message\n", dpt_secs, DPT_SLOT0, DPT_SLOT0 + DPT_SLOTS - 1);
		if (!dpt_be_up(apps) || !dpt_fe_open_graph(apps) || !dpt_fe_up(apps)) {
			say("DP tone: FAIL: a graph step was refused or not answered (above): everything opened is closed again\n");
			dpt_down(apps, "a step failed");
			dpt_set(5);
			g_quiet = true;
			return;
		}
		say("DP tone: THE DP GRAPHS RUN (back end 0x4010 and stream 0x400b started): the tone goes out\n");
		g_quiet = true;
		dpt_prog = now_us();
		dpt_set(2);
		s = 2;
	}
	if (s != 2) {
		return;
	}
	while (dpt_done != dpt_done_in) {
		dpt_done++;
		dpt_prog = now_us();
	}
	if (dpt_sent != dpt_done && now_us() - dpt_prog > 2000000ull && hakios_iceland_dpt_go != 0 && !ending) {
		g_quiet = false;
		say("DP tone: the DSP took no DP buffer for 2 s (%u sent, %u done): the DP sink is not consuming -- closed\n", dpt_sent,
		    dpt_done);
		dpt_set(3);
		dpt_down(apps, "the DSP took no DP buffer for 2 s");
		dpt_set(5);
		return;
	}
	if (dpt_done_bad != dpt_bad_seen) {
		g_quiet = false;
		say("DP tone: %u buffer(s) came back with a status not 0 (piece %u)\n", dpt_done_bad - dpt_bad_seen, dpt_done);
		g_quiet = true;
		dpt_bad_seen = dpt_done_bad;
	}
	if (ending || hakios_iceland_dpt_go == 0) {
		g_quiet = false;
		dpt_set(3);
		dpt_down(apps, ending ? "the sound service ends" : "icedp asked the stop (its engine goes off next)");
		dpt_set(4);
		return;
	}
	if (dpt_frames >= (uint64_t)dpt_secs * TONE_RATE) {
		if (dpt_done == dpt_sent || now_us() - dpt_t0 > ((uint64_t)dpt_secs + 2) * 1000000ull) {
			g_quiet = false;
			dpt_set(3);
			dpt_down(apps, dpt_done == dpt_sent ? "the tone's end, every piece taken back" :
			    "the tone's end, NOT every piece taken back in time + 2 s");
			dpt_set(4);
		}
		return;
	}
	while (dpt_sent - dpt_done < DPT_SLOTS && dpt_frames < (uint64_t)dpt_secs * TONE_RATE) {
		uint32_t slot = DPT_SLOT0 + dpt_sent % DPT_SLOTS, fsr = rd(c2.cb + 0x58);
		int16_t *pcm = (int16_t *)(c2.buf + (vm_offset_t)slot * TONE_PIECE);

		if (fsr != 0 && fsr != c2_fsr_found && !mic_fault(fsr)) {
			g_quiet = false;
			say("DP tone: bank %u FSR %#x (FAR %#x_%08x): a DSP access faulted -- no further piece\n", c2.bank, fsr,
			    rd(c2.cb + 0x64), rd(c2.cb + 0x60));
			dpt_set(3);
			dpt_down(apps, "an SMMU fault on bank 7");
			dpt_set(5);
			return;
		}
		for (uint32_t f = 0; f < TONE_PIECE / 4u; f++) {
			int16_t v = dpt_sample(dpt_frames + f);

			pcm[2 * f] = v;
			pcm[2 * f + 1] = v;
		}
		c2_clean(c2.buf + (vm_offset_t)slot * TONE_PIECE, TONE_PIECE);
		if (!dpt_send(apps, slot)) {
			g_quiet = false;
			dpt_set(3);
			dpt_down(apps, "a DP buffer could not be sent");
			dpt_set(5);
			return;
		}
		dpt_sent++;
		dpt_frames += TONE_PIECE / 4u;
		if (dpt_sent == 1) {
			g_quiet = false;
			say("DP tone: the first piece is out (slot %u, map handle %#x)\n", slot, tone_handle);
			g_quiet = true;
		}
	}
}

/*
 * ---- DPA3 (kit2-dpa3, 02 Dec 2026): macOS's DisplayPort device on the DISPLAY_PORT_RX_0 path -------------------------------
 * Word: icedpa bit 0x40 (absent: DPA2's behaviour; with it the tone is off). IcelandAudioDevice.cpp's "DisplayPort" output
 * device (published at hakios_iceland_dp.c's ask while the link is up and the sink offers LPCM) hands each 5 ms period, at the
 * volume / mute the HAL set, to hakios_iceland_dpa_sink(): a 2 s ring of its own (the speakers' ring and path untouched).
 * This loop (snd_service's, the thread that owns GLINK / GPR):
 *   open   when icedp allows (hakios_iceland_dpt_go != 0) AND macOS runs IO on the device (iceland_audio_dev_dp_running):
 *          at most DPD_START_MS of what waited kept (the newest) and its leading silence dropped, then DPA2's graphs as
 *          they are (back end 0x4010 -> DISPLAY_PORT_SINK 48 kHz / 16 bit / 2 ch; stream 0x400b from port 0x10000002)
 *   feed   4 KB pieces (1024 frames, 21.3 ms) from the ring into C2 slots 10..15, up to 6 at the DSP (128 ms); the first
 *          once 3 pieces wait (or 150 ms passed); later, when the ring has no whole piece while IO runs and the DSP holds
 *          fewer than 2, the rest of a piece is zeros so the stream never starves (an underrun, counted)
 *   close  icedp's stop (HPD low, a mode change: before the device goes and before the engine is off), the service's end,
 *          or idle: macOS's IO stopped DPD_IDLE_MS ago and everything sent came back; a refused step or a DSP that takes no
 *          piece for 2 s closes too and waits for macOS's next IO start. NO PRM message, never an ADSP stop (DPA2's rules).
 * A line every 10 s while open: pieces sent / done, frames from macOS (per second), zeros padded, underruns, the ring (P123-95:
 * a statistics line, icequiet family 0x02; the lines of each opening and closing are in 0x100 unless something went wrong).
 * Sheng (cd89265 package/ShengAudioService.cpp / ShengAudioReach.c, BSD-2-Clause-Patent): the stream graph opened at the
 * client's first StartIO and closed after its last StopIO, a ring between the HAL side and the WR_SH_MEM writer -- this
 * file's shape; sheng has no DP sink and one device only.
 */
#define DPD_RING_FRAMES         96000u          /* 2 s */
#define DPD_PIECE_FRAMES        (TONE_PIECE / 4u)
#define DPD_START_MS            100u            /* (+ the ~90 ms the graphs take to open: dpa2s 262.275 -> 262.364) */
#define DPD_IDLE_MS             3000u
#define DPD_SILENCE             8
static LCK_GRP_DECLARE(dpd_lck_grp, "iceland-dpa");
static LCK_MTX_DECLARE(dpd_lock, &dpd_lck_grp);
static int16_t *dpd_ring;
static uint64_t dpd_head, dpd_tail, dpd_lost;
static uint64_t dpd_from_mac, dpd_from_mac_line, dpd_padded, dpd_underruns, dpd_idle_at, dpd_last_line;
static uint32_t dpd_fail_start = ~0u, dpd_opens;
static bool dpd_primed;
#if XNU_TARGET_OS_OSX
extern volatile uint32_t iceland_audio_dev_dp_running;          /* IcelandAudioDevice.cpp: macOS runs IO on the DP device */
extern volatile uint64_t iceland_audio_dev_dp_starts;
#endif

static bool
dpd_io(void)
{
#if XNU_TARGET_OS_OSX
	return iceland_audio_dev_dp_running != 0;
#else
	return false;
#endif
}

static uint32_t
dpd_start_no(void)
{
#if XNU_TARGET_OS_OSX
	return (uint32_t)iceland_audio_dev_dp_starts;
#else
	return 0;
#endif
}

/* macOS plays to the device, and its IO start is not one whose open already failed */
static bool
dpd_can_open(void)
{
	return dpd_io() && dpd_start_no() != dpd_fail_start;
}

/* the DP device's engine (IcelandAudioDevice.cpp) gives each period here: never waits; what the ring cannot take is lost */
uint32_t hakios_iceland_dpa_sink(const int16_t *frames, uint32_t count);
uint32_t
hakios_iceland_dpa_sink(const int16_t *frames, uint32_t count)
{
	uint32_t taken = 0;

	lck_mtx_lock(&dpd_lock);
	while (dpd_ring != NULL && taken < count && dpd_head - dpd_tail < DPD_RING_FRAMES) {
		uint32_t at = (uint32_t)(dpd_head % DPD_RING_FRAMES);

		dpd_ring[2 * at] = frames[2 * taken];
		dpd_ring[2 * at + 1] = frames[2 * taken + 1];
		dpd_head++;
		taken++;
	}
	dpd_lost += count - taken;
	lck_mtx_unlock(&dpd_lock);
	if (taken != 0 && hakios_iceland_dpt_state != 2 && hakios_iceland_dpt_go != 0) {
		hakios_iceland_ipcc_dsp_kick();         /* a sound service asleep on the doorbell opens the stream at once */
	}
	return taken;
}

static uint64_t
dpd_fill(void)
{
	uint64_t n;

	lck_mtx_lock(&dpd_lock);
	n = dpd_head - dpd_tail;
	lck_mtx_unlock(&dpd_lock);
	return n;
}

/* at an open: at most DPD_START_MS of what waited (the newest), then its leading silence dropped; returns the frames dropped */
static uint64_t
dpd_trim(void)
{
	uint64_t drop = 0, keep = (uint64_t)DPD_START_MS * (TONE_RATE / 1000u);

	lck_mtx_lock(&dpd_lock);
	if (dpd_head - dpd_tail > keep) {
		drop = dpd_head - dpd_tail - keep;
		dpd_tail = dpd_head - keep;
	}
	while (dpd_ring != NULL && dpd_tail != dpd_head) {
		uint32_t at = (uint32_t)(dpd_tail % DPD_RING_FRAMES);
		int32_t l = dpd_ring[2 * at], r = dpd_ring[2 * at + 1];

		if (l < -DPD_SILENCE || l > DPD_SILENCE || r < -DPD_SILENCE || r > DPD_SILENCE) {
			break;
		}
		dpd_tail++;
		drop++;
	}
	lck_mtx_unlock(&dpd_lock);
	return drop;
}

static void
dpd_close(struct gchan *apps, const char *why, uint32_t state_after)
{
	g_quiet = false;
	dpt_set(3);
	say_if(state_after == 5, "DP dev: closing (%s), open %u: %llu frames from macOS, %llu zero frames padded, %llu underrun(s), ring "
	    "%llu ms, %llu frames lost at the ring in all\n", why, dpd_opens, dpd_from_mac, dpd_padded, dpd_underruns,
	    dpd_fill() * 1000 / TONE_RATE, dpd_lost);
	dpt_down(apps, why);
	if (state_after == 5) {
		dpd_fail_start = dpd_start_no();        /* no new try before macOS's next IO start */
	}
	dpt_set(state_after);
}

/* one pass of the sound service's loop for macOS's DisplayPort device (dpt_step's DPA3 form) */
static void
dpd_step(struct gchan *apps, bool ending)
{
	uint32_t s = hakios_iceland_dpt_state;
	bool io = dpd_io();

	if ((s == 0 || s == 4 || s == 5) && hakios_iceland_dpt_go != 0 && !ending && dpd_can_open()) {
		uint64_t t0 = now_us(), waited, dropped;

		dpt_set(1);
		if (hakios_iceland_dpt_go == 0) {       /* icedp's stop crossed the start (dpt_stop's barrier pairs with ours) */
			dpt_set(s);
			return;
		}
		dpt_sent = dpt_done = dpt_bad_seen = 0;
		dpt_done_in = dpt_done_bad = 0;
		dpt_frames = 0;
		dpd_from_mac = dpd_from_mac_line = dpd_padded = dpd_underruns = 0;
		dpd_idle_at = 0;
		dpd_primed = false;
		dpd_opens++;
		dpt_t0 = t0;
		waited = dpd_fill();
		dropped = dpd_trim();
		g_quiet = false;
		say_if(false, "DP dev: macOS plays to the DisplayPort device (IO start %u, open %u): the DISPLAY_PORT_RX_0 graphs open "
		    "now; %llu ms waited in the ring, %llu ms dropped (older than %u ms or leading silence); C2 slots %u-%u; no PRM message\n",
		    dpd_start_no(), dpd_opens, waited * 1000 / TONE_RATE, dropped * 1000 / TONE_RATE, DPD_START_MS, DPT_SLOT0,
		    DPT_SLOT0 + DPT_SLOTS - 1);
		if (!dpt_be_up(apps) || !dpt_fe_open_graph(apps) || !dpt_fe_up(apps)) {
			say("DP dev: FAIL: a graph step was refused or not answered (above): everything opened is closed again; no new "
			    "try before macOS's next IO start\n");
			dpt_down(apps, "a step failed");
			dpd_fail_start = dpd_start_no();
			dpt_set(5);
			g_quiet = true;
			return;
		}
		say_if(false, "DP dev: THE DP GRAPHS RUN (back end 0x4010 and stream 0x400b started) after %llu ms: macOS's audio goes "
		    "out\n", (now_us() - t0) / 1000);
		g_quiet = true;
		dpt_prog = dpd_last_line = now_us();
		dpt_set(2);
		s = 2;
	}
	if (s != 2) {
		return;
	}
	while (dpt_done != dpt_done_in) {
		dpt_done++;
		dpt_prog = now_us();
	}
	if (dpt_sent != dpt_done && now_us() - dpt_prog > 2000000ull && hakios_iceland_dpt_go != 0 && !ending) {
		say("DP dev: the DSP took no DP buffer for 2 s (%u sent, %u done): the DP sink is not consuming\n", dpt_sent, dpt_done);
		dpd_close(apps, "the DSP took no DP buffer for 2 s", 5);
		return;
	}
	if (dpt_done_bad != dpt_bad_seen) {
		g_quiet = false;
		say("DP dev: %u buffer(s) came back with a status not 0 (piece %u)\n", dpt_done_bad - dpt_bad_seen, dpt_done);
		g_quiet = true;
		dpt_bad_seen = dpt_done_bad;
	}
	if (ending || hakios_iceland_dpt_go == 0) {
		dpd_close(apps, ending ? "the sound service ends" : "icedp asked the stop: the device goes and the engine is off next",
		    4);
		return;
	}
	if (io) {
		dpd_idle_at = 0;
	} else if (dpd_idle_at == 0) {
		dpd_idle_at = now_us();
	}
	if (!io && now_us() - dpd_idle_at > (uint64_t)DPD_IDLE_MS * 1000ull && dpd_fill() == 0 && dpt_sent == dpt_done) {
		dpd_close(apps, "idle: macOS's IO stopped 3 s ago, everything sent came back", 4);
		return;
	}
	if (!dpd_primed && (dpd_fill() >= 3u * DPD_PIECE_FRAMES || now_us() - dpt_t0 > 150000ull || !io)) {
		dpd_primed = true;
	}
	while (dpd_primed && dpt_sent - dpt_done < DPT_SLOTS) {
		uint32_t slot = DPT_SLOT0 + dpt_sent % DPT_SLOTS, fsr, take;
		int16_t *pcm = (int16_t *)(c2.buf + (vm_offset_t)slot * TONE_PIECE);
		uint64_t avail = dpd_fill();

		if (avail < DPD_PIECE_FRAMES && (io ? dpt_sent - dpt_done >= 2 : avail == 0)) {
			break;          /* IO on: a whole piece later; IO off: what is left went out, then nothing (the DSP drains) */
		}
		fsr = rd(c2.cb + 0x58);
		if (fsr != 0 && fsr != c2_fsr_found && !mic_fault(fsr)) {
			g_quiet = false;
			say("DP dev: bank %u FSR %#x (FAR %#x_%08x): a DSP access faulted -- no further piece\n", c2.bank, fsr,
			    rd(c2.cb + 0x64), rd(c2.cb + 0x60));
			dpd_close(apps, "an SMMU fault on bank 7", 5);
			return;
		}
		take = (uint32_t)LESSER(avail, (uint64_t)DPD_PIECE_FRAMES);
		lck_mtx_lock(&dpd_lock);
		for (uint32_t f = 0; f < take && dpd_ring != NULL; f++) {
			uint32_t at = (uint32_t)((dpd_tail + f) % DPD_RING_FRAMES);

			pcm[2 * f] = dpd_ring[2 * at];
			pcm[2 * f + 1] = dpd_ring[2 * at + 1];
		}
		dpd_tail += take;
		lck_mtx_unlock(&dpd_lock);
		if (take < DPD_PIECE_FRAMES) {
			bzero(pcm + 2 * take, (DPD_PIECE_FRAMES - take) * 4u);
			dpd_padded += DPD_PIECE_FRAMES - take;
			if (io && now_us() - dpt_t0 > 500000ull) {
				dpd_underruns++;
			}
		}
		c2_clean(c2.buf + (vm_offset_t)slot * TONE_PIECE, TONE_PIECE);
		if (!dpt_send(apps, slot)) {
			dpd_close(apps, "a DP buffer could not be sent", 5);
			return;
		}
		dpt_sent++;
		dpt_frames += DPD_PIECE_FRAMES;
		dpd_from_mac += take;
		if (dpt_sent == 1) {
			g_quiet = false;
			say_if(false, "DP dev: the first piece is out (slot %u, map handle %#x, %u frames from macOS)\n", slot, tone_handle,
			    take);
			g_quiet = true;
		}
	}
	if (!hakios_icequiet(0x02u) && now_us() - dpd_last_line >= 10000000ull) {      /* (P123-95: a statistics line) */
		dpd_last_line = now_us();
		g_quiet = false;
		say("DP dev: %llu s: %u pieces sent, %u done (%u status not 0); %llu frames from macOS (%llu/s in the last 10 s), %llu zero "
		    "frames padded, %llu underrun(s); ring %llu ms, %llu frames lost at the ring in all; macOS IO %s\n",
		    (now_us() - dpt_t0) / 1000000ull, dpt_sent, dpt_done, dpt_done_bad, dpd_from_mac,
		    (dpd_from_mac - dpd_from_mac_line) / 10, dpd_padded, dpd_underruns, dpd_fill() * 1000 / TONE_RATE, dpd_lost,
		    io ? "running" : "stopped");
		dpd_from_mac_line = dpd_from_mac;
		g_quiet = true;
	}
}

/* one amplifier bus taken (pins to GPIO, lines idle) / given back as found */
static uint32_t amp_bus_found[2];

static bool
amp_bus_take(unsigned b)
{
	amp_sda = amp_bus[b].sda;
	amp_scl = amp_bus[b].scl;
	amp_bus_found[0] = rd(AMP_CTL(amp_sda));
	amp_bus_found[1] = rd(AMP_CTL(amp_scl));
	amp_pin_gpio(amp_sda);
	amp_pin_gpio(amp_scl);
	delay_for_interval(10, NSEC_PER_USEC);  /* the lines settle behind the mux, whatever the bus clock is */
	if (amp_level(amp_sda) && amp_level(amp_scl)) {
		amp_bus_clear();        /* whatever the mux switch looked like to the slaves: 9 clocks + STOP first */
		return true;
	}
	say("tone: %s is not idle (SDA %u SCL %u): nothing sent on it\n", amp_bus[b].bus, amp_level(amp_sda),
	    amp_level(amp_scl));
	wr(AMP_CTL(amp_sda), amp_bus_found[0]);
	wr(AMP_CTL(amp_scl), amp_bus_found[1]);
	settle();
	return false;
}

static void
amp_bus_give(void)
{
	wr(AMP_CTL(amp_sda), amp_bus_found[0]);
	wr(AMP_CTL(amp_scl), amp_bus_found[1]);
	settle();
}

/* level B for all six (amp_init + amp_check): powered down, muted, TDM set */
static bool
tone_amps_prepare(void)
{
	unsigned ready = 0, fails0 = amp_write_fails;

	for (int i = 0; amp_thread_busy && i < 150; i++) {
		sleep_ms(100);
	}
	if (amp_thread_busy) {
		say("tone: iceamp's thread still has the amplifier buses after 15 s\n");
		return false;
	}
	if (amp_tlmm == 0) {
		amp_tlmm = ml_io_map(AMP_TLMM_PHYS, AMP_TLMM_SIZE);
	}
	if (amp_tlmm == 0) {
		say("tone: TLMM not mapped\n");
		return false;
	}
	amp_log_writes = false;                 /* (level B's 298 writes; failures still logged) */
	for (unsigned b = 0; b < 2; b++) {
		if (!amp_bus_take(b)) {
			continue;
		}
		for (unsigned d = 0; d < 6; d++) {
			if (amp_dev[d].bus == b && amp_init(d) && amp_check(d)) {
				ready++;
			}
		}
		amp_bus_give();
	}
	say("tone: amplifiers: %u of 6 initialised (level B), POWERED DOWN AND MUTED; %u writes not acknowledged\n", ready,
	    amp_write_fails - fails0);
	return ready == 6 && amp_write_fails == fails0;
}

/*
 * Kit 17w: the cap's most raised (owner's go, 1 Nov) from 3277 (-20.0 dBFS) to 29204 (-1.0 dBFS): Linux's ceiling for
 * these speakers (0.27r6: DSP stream volume 0 dB = 8192 = stock's PAL ceiling, amplifiers at the board's values from
 * tfa9865.c / stock's tfa98xx.cnt, unchanged; 0.28-3: PipeWire limiter at -1 dBFS). Stock's own ceiling is the same
 * 0 dB stream (its TFADSP limiter can only lower it). Nothing else changes: same amplifier writes as level D (17o2).
 *
 * iceamp_stat=1 (default 0): the amplifiers' protection / status flags read (READ ONLY: no register written, the
 * latched interrupts are not cleared) after up, 2 s into the sound, before down and after down. The TFA9865 is read
 * as a TFA2-family part (its INT_CLEAR 0x44 / INT_ENABLE 0x48 = 0x071e in tfa9865.c match the TFA2 map; the layout
 * is otherwise UNVERIFIED for this part, so the raw values are logged): 0x10 STATUS_FLAGS0 (bit 0 VDDS, 1 PLLS,
 * 2 OTDS over-temperature, 3 OVDS over-voltage, 4 UVDS under-voltage, 5 CLKS, 8 SPKS speaker error, 9 ACS, 10 SWS,
 * 11 WDS, 12 AMPS, 15 BODNOK), 0x11 STATUS_FLAGS1 and 0x13 STATUS_FLAGS3 (clip / DC-DC flags in TFA2 maps; raw),
 * 0x1b / 0x1c (battery / temperature readings in TFA2 maps; raw), 0x40-0x42 the latched interrupt status (bits as
 * 0x10, so 0x40 holds any OTDS / OVDS / UVDS / SPKS seen while up).
 *
 * w4-audio, after tablet run w4-audio-r5a-login-1 (16 Nov; 7 sounds, all six amplifiers, 4 reads each): the TFA2 names do
 * NOT hold for 0x10 on this part. It read 0x7eaf every time, powered down and muted as well as up and playing -- with
 * the TFA2 map its PLL-lock, clocks and amplifier-switching bits would have to change between the two. So the line no
 * longer prints "OTDS / OVDS / UVDS / SPKS" from it (the old line's "UVDS 0" was no low supply, and its "OTDS 1" no
 * alarm: in NXP's lists those three are ok flags anyway). What does follow the state is 0x11: 0x18 powered down, 0x899
 * up (once 0xe89, 2 s into macOS's own sound); 0x13, 0x1b, 0x1c and 0x40-0x42 read 0 throughout. The line prints the
 * raw values and says whether 0x10 / 0x11 / 0x40 are what that run had; "NOT AS RUN r5a" is something to read, not a
 * verdict. The real protection flags of this part are not known.
 */
/*
 * round 5b: on by default (1): with no protection flags known, every run's status lines are compared with run r5a's.
 * The look "2 s into the sound" holds this thread for six amplifiers' reads while a stream plays, so it needs
 * iceamp_stat=2; iceamp_stat=0 turns the reads off.
 *
 * w4-audio round 5c (16 Nov): the vendor's field lists, and the guard that uses them. 0x10 is LATCHED (write 1 to
 * clear): bits 1 OTDS, 2 UVDS, 3 OVDS and 9-14 the output stages' over-current ok flags (1 = good), bit 4 OCDS
 * over-current and bit 15 DCTH DC on the speaker (1 = bad), bits 0 VDDS, 5 NOCLK, 6 CLKOOR and 7 DCOCPOK (0 = the
 * booster's current limit) notes only. The latch is why earlier runs read 0x7eaf every time: healthy, with the power-on
 * and no-clock latches never cleared. 0x11 bit 12 CLIPS and bit 2 TDMERR (live), 0x12 bits 0-3 MANSTATE (9 read while
 * playing), 0x13 bit 0 BODNOK / bit 1 QPFAIL (latched), 0x40 the latched interrupts, cleared by writing 0x44 (1 boost
 * over-current, 2 over-temperature, 3 amplifier over-current, 4 under-voltage, 7 DC, 8 brown-out, 10 over-voltage). The
 * guard clears those latches when the amplifiers come up and polls the six every 250 ms while they are up. An alarm: an
 * ok flag 0, an over-current, DC, brown-out or charge pump, a latched interrupt, a manager state other than the one it
 * came up in, or two failed reads in a row. The poll is 30 register reads (some 12 ms at iceamp_khz=400, 26 ms at 100) four times
 * a second on the sender's thread, which holds up to 12 pieces (0.25 s) ahead at the DSP.
 */
static uint32_t amp_stat = 1;
/*
 * round 5c: the amplifiers' guard (iceamp_guard), and what it keeps per amplifier: the manager state each one had right
 * after it came up (0xff = not known), the failed reads in a row, and the notes already logged since the last power-up
 * (bits 0-5, see amp_guard_poll).
 */
static uint8_t amp_guard_manstate[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };
static uint8_t amp_guard_bad_reads[6];
static uint16_t amp_guard_noted[6];
/*
 * round 6, information only (no alarm reads these): the amplifier's mode in 0x11 / 0x12 by the vendor's field list
 * (tfa9866n3: 0x11 bit 3 LPMS low power, 4 LNMS low noise, 5 FWRMS follower, 6 BSTMS boost, 9 SWS amplifier engaged,
 * 10 AMPS enabled, 14 VGBS Vddp above Vbat; 0x12 bits 7:4 AMPSTE, 12:11 QPCLKSTS). Run w4-audio-r5c-stock-1: 0x899 /
 * 0x4709 = clocks up, low power + low noise, NOT engaged (no signal in the slot); 0xe89 / 0x929 engaged in low power
 * mode (quiet tones, Glass); 0xea1 / 0x9a9 follower mode; 0x4ec1 / 0x19a9 boost mode with Vddp above Vbat (the tone at
 * the cap 13045). A line when an amplifier's mode changes (at most 5 per power-up), and per power-up how many polls
 * found it engaged and in boost mode: an amplifier that never engages while sound goes out has no signal.
 */
#define AMP_MODE_BITS           0x4678u         /* VGBS, SWS, AMPS(0x400), BSTMS, FWRMS, LNMS, LPMS */
static uint16_t amp_mode_last[6], amp_mode_polls[6], amp_mode_engaged[6], amp_mode_boost[6];
static uint8_t amp_mode_notes[6];

static void
amp_mode_note(unsigned d, int32_t s1, int32_t s2)
{
	uint16_t mode = (uint16_t)(s1 & AMP_MODE_BITS);

	amp_mode_polls[d]++;
	amp_mode_engaged[d] += (s1 & 0x0200) != 0;
	amp_mode_boost[d] += (s1 & 0x0040) != 0;
	if (mode == amp_mode_last[d] || amp_mode_notes[d] >= 5) {
		return;
	}
	amp_mode_last[d] = mode;
	amp_mode_notes[d]++;
	if (hakios_icequiet(0x100u)) {          /* P123-95: up to 30 information lines at every sound: icequiet=0 only */
		return;
	}
	say("amp: mode: %s: 0x11 %#x 0x12 %#x: engaged %u, low power %u, low noise %u, follower %u, boost %u, Vddp above "
	    "Vbat %u, AMPSTE %#x, QPCLKSTS %u (information)\n", amp_dev[d].name, s1, s2, (s1 >> 9) & 1, (s1 >> 3) & 1,
	    (s1 >> 4) & 1, (s1 >> 5) & 1, (s1 >> 6) & 1, (s1 >> 14) & 1, (s2 >> 4) & 0xf, (s2 >> 11) & 3);
}

static void
amp_status(unsigned d, const char *when)
{
	unsigned a = amp_dev[d].addr;
	int32_t s0 = amp_read_retry(a, 0x10), s1 = amp_read_retry(a, 0x11), s3 = amp_read_retry(a, 0x13),
	    r1b = amp_read_retry(a, 0x1b), r1c = amp_read_retry(a, 0x1c), i0 = amp_read_retry(a, 0x40),
	    i1 = amp_read_retry(a, 0x41), i2 = amp_read_retry(a, 0x42);
	/*
	 * round 6: with the guard on, the latches are cleared at power-up, so 0x10 reads 0x7e8e (54 reads of run
	 * w4-audio-r5c-quiet-1, 48 of r5c-stock-1) where run r5a had 0x7eaf; 0x11 up is 0x881 plus mode bits (0x899, 0xe89,
	 * 0xea1, 0x4ec1 seen). The line says "as expected" for those and no longer "NOT AS RUN r5a" for every healthy read.
	 */
	bool known = (s0 == 0x7eaf || s0 == 0x7e8e) && (s1 == 0x18 || (s1 & ~(int32_t)AMP_MODE_BITS) == 0x881) &&
	    i0 == 0 && i1 == 0 && i2 == 0;

	say_if(!known, "amp: status %s: %s: 0x10 %#x 0x11 %#x 0x13 %#x 0x1b %#x 0x1c %#x 0x40-0x42 %#x %#x %#x (raw; 0x11: 0x18 "
	    "powered down, 0x881 + mode bits up): %s\n", when, amp_dev[d].name, s0, s1, s3, r1b, r1c, i0, i1, i2,
	    s0 < 0 || s1 < 0 || i0 < 0 ? "A READ FAILED" : known ? "as expected" :
	    "NOT AS EXPECTED (0x7e8e / 0x7eaf, 0x18 / 0x881 + mode bits, 0 0 0)");
}

/* the six amplifiers' status, each bus taken and given back as tone_amps_power does */
static void
amp_status_all(const char *when)
{
	for (unsigned b = 0; b < 2; b++) {
		if (!amp_bus_take(b)) {
			continue;
		}
		for (unsigned d = 0; d < 6; d++) {
			if (amp_dev[d].bus == b) {
				amp_status(d, when);
			}
		}
		amp_bus_give();
	}
}

/*
 * round 5c: clears the latched status (0x10, 0x13) and the interrupt status (0x40 through 0x44) so that what is read
 * later happened in this power cycle; the same three registers hold nothing else. The bus is held by the caller.
 */
static void
amp_guard_clear(unsigned d)
{
	unsigned a = amp_dev[d].addr;

	amp_w(a, 0x10, 0xfeff);
	amp_w(a, 0x13, 0x0003);
	amp_w(a, 0x44, 0xffff);
	amp_guard_bad_reads[d] = 0;
	amp_guard_noted[d] = 0;
	amp_mode_last[d] = 0xffff;
	amp_mode_polls[d] = amp_mode_engaged[d] = amp_mode_boost[d] = 0;
	amp_mode_notes[d] = 0;
	/* round 6: the boost ceiling and the limiter as this power cycle has them */
	if (!amp_levels(d, "at power-up", false)) {
		amp_level_alarm = true;
	}
}

/*
 * round 5c: one poll of the six, each bus taken and given back as tone_amps_power does: 30 register reads. False if an
 * amplifier has an alarm (a failed read counts only from the second in a row). *clips rises once for the poll if any
 * amplifier clips, not once per amplifier.
 */
static bool
amp_guard_poll(uint32_t *clips)
{
	bool was = g_quiet, alarm = false, clipped = false;

	g_quiet = false;                /* the service runs quiet: its guard's lines have to be seen */
	if (amp_level_alarm) {          /* round 6: amp_levels() at this power-up */
		amp_level_alarm = false;
		alarm = true;
		say("amp: GUARD ALARM: a boost ceiling above the wanted one, an attenuation under stock's 5 or a failed read of "
		    "them at power-up (the amp: levels lines)\n");
	}
	for (unsigned b = 0; b < 2; b++) {
		if (!amp_bus_take(b)) {
			continue;
		}
		for (unsigned d = 0; d < 6; d++) {
			unsigned a;
			int32_t s0, s1, s2, s3, i0;
			bool state;

			if (amp_dev[d].bus != b) {
				continue;
			}
			a = amp_dev[d].addr;
			s0 = amp_read_retry(a, 0x10);
			s1 = amp_read_retry(a, 0x11);
			s2 = amp_read_retry(a, 0x12);
			s3 = amp_read_retry(a, 0x13);
			i0 = amp_read_retry(a, 0x40);
			if (s0 < 0 || s1 < 0 || s2 < 0 || s3 < 0 || i0 < 0) {
				if (amp_guard_bad_reads[d] < 255) {
					amp_guard_bad_reads[d]++;
				}
				say("amp: guard: %s: a read failed (%u in a row)\n", amp_dev[d].name,
				    (unsigned)amp_guard_bad_reads[d]);
				if (amp_guard_bad_reads[d] >= 2) {      /* one failed poll is a retry, not an alarm */
					alarm = true;
				}
				continue;
			}
			amp_guard_bad_reads[d] = 0;
			state = amp_guard_manstate[d] != 0xff && (s2 & 0xf) != amp_guard_manstate[d];
			if ((s0 & 0x000e) != 0x000e || (s0 & 0x0010) != 0 || (s0 & 0x7e00) != 0x7e00 ||
			    (s0 & 0x8000) != 0 || (s3 & 0x0003) != 0 || (i0 & 0x059e) != 0 || state) {
				alarm = true;
				say("amp: GUARD ALARM: %s:%s%s%s%s%s%s%s 0x10 %#x 0x11 %#x 0x12 %#x 0x13 %#x 0x40 %#x\n",
				    amp_dev[d].name,
				    (s0 & 0x000e) != 0x000e ? " a temperature / supply / over-voltage ok flag is 0;" : "",
				    (s0 & 0x0010) != 0 ? " over-current;" : "",
				    (s0 & 0x7e00) != 0x7e00 ? " an output stage's over-current ok flag is 0;" : "",
				    (s0 & 0x8000) != 0 ? " DC on the speaker;" : "",
				    (s3 & 0x0003) != 0 ? " brown-out or charge pump;" : "",
				    (i0 & 0x059e) != 0 ? " an interrupt is latched;" : "",
				    state ? " the manager left its playing state;" : "",
				    s0, s1, s2, s3, i0);
			}
			amp_mode_note(d, s1, s2);
			if ((amp_guard_noted[d] & 0x0001) == 0) {       /* the notes, each once per power-up */
				amp_guard_noted[d] |= 0x0001;
				say_if(s0 != 0x7e8e || s3 != 0 || i0 != 0, "amp: guard: %s: first read after the clear: 0x10 %#x (0x7e8e "
				    "expected) 0x11 %#x 0x12 %#x 0x13 %#x 0x40 %#x\n", amp_dev[d].name, s0, s1, s2, s3, i0);
			}
			if ((s1 & 0x1000) != 0) {               /* CLIPS */
				clipped = true;
				if ((amp_guard_noted[d] & 0x0002) == 0) {
					amp_guard_noted[d] |= 0x0002;
					say("amp: guard: %s: note:%s (0x10 %#x 0x11 %#x)\n", amp_dev[d].name,
					    " clipping (CLIPS)", s0, s1);
				}
			}
			if ((s0 & 0x0060) != 0 && (amp_guard_noted[d] & 0x0004) == 0) {          /* NOCLK or CLKOOR */
				amp_guard_noted[d] |= 0x0004;
				say("amp: guard: %s: note:%s (0x10 %#x 0x11 %#x)\n", amp_dev[d].name,
				    " no clock / clock out of range latched", s0, s1);
			}
			if ((s0 & 0x0080) == 0 && (amp_guard_noted[d] & 0x0008) == 0) {          /* DCOCPOK 0 */
				amp_guard_noted[d] |= 0x0008;
				say("amp: guard: %s: note:%s (0x10 %#x 0x11 %#x)\n", amp_dev[d].name,
				    " the booster's current limit was hit (DCOCPOK 0)", s0, s1);
			}
			if ((s1 & 0x0104) != 0 && (amp_guard_noted[d] & 0x0010) == 0) {          /* TDMERR or TDMLUTER */
				amp_guard_noted[d] |= 0x0010;
				say("amp: guard: %s: note:%s (0x10 %#x 0x11 %#x)\n", amp_dev[d].name, " a TDM error", s0, s1);
			}
		}
		amp_bus_give();
	}
	if (clipped) {
		(*clips)++;
	}
	g_quiet = was;
	return !alarm;
}

/*
 * round 5c: AMPGAIN 0 and H_MUTE on all six. The caller powers them down next; the gain stays 0 until the next boot's
 * init.
 */
static void
amp_guard_silence(void)
{
	for (unsigned b = 0; b < 2; b++) {
		if (!amp_bus_take(b)) {
			continue;
		}
		for (unsigned d = 0; d < 6; d++) {
			unsigned a;

			if (amp_dev[d].bus != b) {
				continue;
			}
			a = amp_dev[d].addr;
			amp_update(a, 0x52, 0x1fe0, 0);                 /* AMPGAIN 0: silent */
			amp_update(a, 0x58, 0x0002, 0x0002);             /* H_MUTE */
		}
		amp_bus_give();
	}
	say("amp: guard: AMPGAIN 0 and mute written to all six\n");
}

/*
 * tfa9865.c's DAPM order for all six. Up: POWER (DEVICE_CONTROL power down 0), its POST_PMU (SYS_CONTROL1 MANSCONF 1),
 * AMP (DEVICE_CONTROL bit 3 = 1), mute_stream 0 (MISC_CONTROL H_MUTE 0). Down: the reverse (H_MUTE 1, AMP 0, PRE_PMD
 * MANSCONF 0, power down 1) -- always run in full. Each amplifier is read back. P123-95: about 150 lines at every sound, now that
 * the service has no end: a write not acknowledged and a state that is not as wanted always, the rest with icequiet=0.
 */
static bool
tone_amps_power(bool up)
{
	unsigned good = 0, fails0 = amp_write_fails;
	bool failed[6] = { false };

	amp_log_writes = !hakios_icequiet(0x100u);
	for (unsigned b = 0; b < 2; b++) {
		if (!amp_bus_take(b)) {
			continue;
		}
		if (amp_stat && !up) {
			for (unsigned d = 0; d < 6; d++) {
				if (amp_dev[d].bus == b) {
					amp_status(d, "before down");
				}
			}
		}
		if (!up) {                              /* round 6: what the guard's polls saw of each one's mode */
			for (unsigned d = 0; d < 6; d++) {
				if (amp_dev[d].bus == b && amp_mode_polls[d] != 0) {
					say_if(false, "amp: mode: %s: engaged in %u of %u polls, boost mode in %u%s\n", amp_dev[d].name,
					    (unsigned)amp_mode_engaged[d], (unsigned)amp_mode_polls[d], (unsigned)amp_mode_boost[d],
					    amp_mode_engaged[d] == 0 ? ": NEVER ENGAGED (no signal in its slot?)" : "");
					amp_mode_polls[d] = 0;
				}
			}
		}
		for (unsigned step = 0; step < 4; step++) {
			mic_meanwhile(true);            /* P123-96: a recording goes on while this takes its 170 ms */
			for (unsigned d = 0; d < 6; d++) {
				unsigned a = amp_dev[d].addr;
				int32_t r;

				if (amp_dev[d].bus != b) {
					continue;
				}
				/* up: an amplifier whose step failed gets no later step (it stays powered down / muted, as DAPM
				 * would stop at a failed widget); down: always every step */
				if (up && failed[d]) {
					continue;
				}
				switch (up ? step : 3 - step) {
				case 0:
					r = amp_update(a, 0x00, 0x0001, up ? 0 : 0x0001);       /* power down */
					break;
				case 1:
					r = amp_update(a, 0x01, 0x0004, up ? 0x0004 : 0);       /* MANSCONF */
					break;
				case 2:
					r = amp_update(a, 0x00, 0x0008, up ? 0x0008 : 0);       /* amplifier enable */
					break;
				default:
					r = amp_update(a, 0x58, 0x0002, up ? 0 : 0x0002);       /* H_MUTE */
					break;
				}
				if (r < 0 && !failed[d]) {
					failed[d] = true;
					say("tone: amp %s: a step %s failed%s\n", amp_dev[d].name, up ? "up" : "down", up ?
					    ": no further step up for it" : ": the other steps down still run");
				}
			}
		}
		sleep_ms(10);
		if (up) {                               /* round 5c: what is read below happened in this power cycle */
			for (unsigned d = 0; d < 6; d++) {
				if (amp_dev[d].bus == b) {
					/*
					 * P123-T3: at 100 kHz the state is read some 50 ms after the power-up, and every amplifier was in its
					 * playing state (9) then; over the faster bus that would be after 28. The guard compares each later look
					 * with the state read below, so 9 is waited for here (20 ms at the most: without a clock it never comes).
					 */
					for (int i = 0; amp_khz > 100 && i < 20; i++) {
						const int32_t st = amp_read_retry(amp_dev[d].addr, 0x12);

						if (st < 0 || (st & 0xf) == 9) {
							break;
						}
						sleep_ms(1);
					}
					amp_guard_clear(d);
				}
			}
		}
		for (unsigned d = 0; d < 6; d++) {
			unsigned a = amp_dev[d].addr;
			int32_t c0, c1, st, mute;
			bool as_wanted;

			if (amp_dev[d].bus != b) {
				continue;
			}
			mic_meanwhile(true);
			c0 = amp_read_retry(a, 0x00);
			c1 = amp_read_retry(a, 0x01);
			st = amp_read_retry(a, 0x12);
			mute = amp_read_retry(a, 0x58);
			as_wanted = c0 >= 0 && c1 >= 0 && mute >= 0 && (up ? (!(c0 & 1) && (c0 & 8) && (c1 & 4) && !(mute & 2)) :
			    ((c0 & 1) && !(c0 & 8) && (mute & 2)));
			good += as_wanted;
			say_if(!as_wanted, "tone: amp %s: DEVICE_CONTROL %#x (power down %u, amplifier %u), SYS_CONTROL1 %#x (MANSCONF "
			    "%u), STATUS2 %#x (manager state %u), MISC %#x (mute %u): %s\n", amp_dev[d].name, c0, c0 & 1, (c0 >> 3) & 1,
			    c1, (c1 >> 2) & 1, st, st & 0xf, mute, (mute >> 1) & 1, as_wanted ? (up ? "UP, UNMUTED" :
			    "MUTED, POWERED DOWN") : "NOT AS WANTED");
			if (up) {
				/* round 5c: the manager state it came up in, what the guard compares each poll against */
				amp_guard_manstate[d] = st >= 0 ? (uint8_t)(st & 0xf) : 0xff;
			}
			if (amp_stat) {
				amp_status(d, up ? "after up" : "after down");
			}
		}
		amp_bus_give();
	}
	amp_log_writes = false;
	return good == 6 && amp_write_fails == fails0;
}

/*
 * ---- Sound service S1 (boot-arg icesnd=1 with icetone=1, OFF by default) ----------------------------------------------
 * Level D's whole path (amplifiers ready, C2, the back end, the stream graph) kept up with no time limit (P123-95:
 * icesnd_secs=0, built in; icesnd_secs=10..3600 on a line: for that many seconds, 3600 = as before; with reset-after= it
 * ends 12 s before the restart in either case) as a sink of /dev/redwood-audio (redwood_audio.c, the device dada's
 * userland audio plug-in writes: 48 kHz,
 * 2 x 16 bit; the sink as hakios_dada_audio.c's, credited): what is written goes into a 2 s ring and from there, in
 * level D's 4 KB pieces (WR_SH_MEM_EP, IOVA | sid << 32), to the DSP. Every sample is scaled by icesnd_cap / 32767
 * (default until 16 Nov 327: full scale -> -40.02 dBFS, as the tone; now SND_CAP_DEFAULT, -20.0 dBFS, see there) and
 * clamped to +-cap (a sample above the cap is never sent);
 * iOS's mute (REDWOOD_AUDIO_SET_VOLUME muted) sends zeros (its level is not applied yet: S2). The amplifiers come up
 * (tone_amps_power) only when a piece that is not silence is about to go out, and go down after 3 s without one, at the
 * end and on any failure; bank 7's FSR is read before every piece (a fault stops the service). icesnd_selftest=1: 5 s
 * after the start the kernel itself writes level D's 440 Hz (full scale, 1 s) into the ring at real time, as a writer
 * would -- the path proven without userland. Loud (needs the owner's explicit go): icesnd_cap above 327 is taken only
 * with icesnd_loud=1 and at most SND_CAP_LOUD_MAX (17w: 29204 = -1.0 dBFS; 17o-17v: 3277 = -20.0 dBFS); otherwise the cap stays 327 and a line says so.
 * No new kind of hardware write: the same writes as level D (17o2), repeated as the sound starts and stops.
 * w4-audio round 5b (16 Nov): with icesnd_iogate=1 (the default) the amplifiers come up as soon as the audio server
 * starts IO (iceland_audio_dev_running, bit 0), before the first sample, and the silent backlog waiting in the ring is
 * dropped then; they go down 5 s after the later of the last sound and the end of IO, never while IO runs. With
 * icesnd_feed=1 (the default) a piece of zeros goes out while they are up and the ring is empty and the DSP holds fewer
 * than two pieces, so the path never starves (at most 43 ms before the next real frame). Both 0: the old behaviour.
 */
#define SND_RING_FRAMES         96000u          /* 2 s */
#define SND_PIECE_FRAMES        (TONE_PIECE / 4u)
#define SND_SILENCE             8
#define SND_QUIET_MS            5000u           /* (3000 until w4-audio-r4d; 5 s as Linux's soc-core keeps a path up) */
#define SND_CAP_LOUD_MAX        29204           /* 17w: 20 log10(29204 / 32767) = -1.00 dBFS, Linux's ceiling */
/*
 * w4-audio (owner, 16 Nov: "volume levels should be matching OxygenOS and Fedora Linux in our setup"): the stock levels.
 * What both systems have in common and this path already has: the DSP's stream volume at Q13 8192 = 0 dB (TONE_VOL; Fedora's
 * control "stream0.vol_ctrl0 MultiMedia1 Playback Volu" reads 8192 of at most 8192 on the tablet; OxygenOS sets a linear
 * 0..1.0 stream factor), and the six amplifiers at the board's register values, which hold their only two level fields
 * (0x5f bits 9:5 = 5, an attenuation; 0x76 bits 15:8 = 0xf0 on the middle pair, the largest boost voltage): amp_init()
 * writes the driver's lists unchanged, and now reads both fields back (amp_gain_fields).
 * What Fedora adds in front (its speaker sink, /usr/share/pipewire/pipewire.conf.d/62-iceland-speakers.conf, read on the
 * tablet): a 150 Hz 4th-order high-pass, a cuts-only tone fitted to stock's response, a 2.5:1 compressor over -24 dBFS
 * with 9 dB of make-up, and a limiter at -1 dBFS. So no sample ever leaves Fedora above -1.0 dBFS (29204: the hard
 * ceiling here too, SND_CAP_LOUD_MAX), and a full-scale steady tone leaves it, at full volume, at about -8 dBFS at the
 * most (1.2 kHz; 440 Hz: about -10 dBFS) -- an ESTIMATE from the chain's static curves (scratchpad w4-audio/v09-hp.py),
 * to be replaced by a measurement of Fedora with the same microphone.
 * With icesnd_tone=0 this path has the high-pass (snd_hp) and no compressor, so full scale maps to SND_CAP_STOCK = 13045
 * (-8.0 dBFS), the stock level: never louder than Fedora for the loudest steady signal, quieter than it for quiet material
 * (which Fedora's make-up raises). With icesnd_tone=1 (P123-97, below) it has all four of Fedora's stages, the limiter at the
 * cap. The stock level is NOT the default (SND_CAP_DEFAULT below); it and anything else above the default, up to the
 * ceiling, needs icesnd_loud=1.
 */
#define SND_CAP_STOCK           13045           /* 20 log10(13045 / 32767) = -8.00 dBFS */
/*
 * Owner, 16 Nov, later the same day: "don't play any high volume now". The cap a line without icesnd_cap gets is
 * -20.0 dBFS again (3277, the level of tablet run w4-audio-d2-2l-r3), and anything above it -- the stock level
 * included -- needs icesnd_loud=1, the owner's go, as before: a word missing from the line can no longer be loud.
 */
#define SND_CAP_DEFAULT         3277            /* 20 log10(3277 / 32767) = -20.00 dBFS */
#define SND_PREROLL_MS          300u            /* amplifiers up and unmuted this long before the first piece with sound */
static LCK_GRP_DECLARE(snd_lck_grp, "iceland-snd");
static LCK_MTX_DECLARE(snd_lock, &snd_lck_grp);
static int16_t *snd_ring;
static uint64_t snd_head, snd_tail, snd_lost;
static uint32_t snd_wanted, snd_selftest, snd_cap = SND_CAP_DEFAULT, snd_hp_on = 1, snd_preroll = SND_PREROLL_MS;
/*
 * P123-95: the service's end. snd_secs: how long it runs, 0 = no time limit. snd_end: the uptime (s) at which it ends
 * because the run does (reset-after= on the line), 0 = never. snd_how: how its last run ended -- by a failure (a start that
 * never got to the loop is one too), by an amplifier alarm, or as asked.
 */
enum { SND_FAILED, SND_ALARM, SND_ASKED };
static uint32_t snd_secs, snd_end;
static uint8_t snd_how, snd_tries;
/*
 * w4-audio round 5b: the amplifiers follow the audio server's IO (icesnd_iogate, the default), and while they are up a
 * piece of zeros keeps the stream from starving (icesnd_feed, the default). Both 0: the amplifiers come up with the
 * first sound and no piece of zeros is made.
 */
/*
 * CH2 item 3 (30 Nov, owner "Go for 1, 2, 3"), boot-arg icesnd_clkfirst=1 (default 0: as before): the TDM clock before the
 * amplifiers leave power-down, and still running when they go down. UniXNU-caihong 9977d5de package/PadAudio.cpp:713 and
 * PadAw882xx.h:62 (BSD-2-Clause-Patent; its AW88261 need the TDM bit clock / frame sync live for their PLL) for our six
 * TFA9865. Sheng (CS35L43) and Linux tfa9865.c (DAPM: the DAI's clock is up before the POWER widget's event) have the same
 * order. Ours already has it for playback (C1's PRI_TDM_IBIT request and back end GRAPH_START before the service, the
 * amplifiers up with the first IO / sound, down before the graphs stop; the guard's NOCLK note was never on a tablet run),
 * but level B (amp_init: power down 0 on the amplifiers' own oscillator for the variant reads) runs before any clock. With
 * the word: (1) level B runs in C1 after the back end's GRAPH_START (tone_play), not before C2 (stage 2 / 3 only);
 * (2) each power-up and power-down (snd_amps) samples the bit clock / frame sync pads first (gpio122 / gpio125 input bits,
 * au_sample's read): no clock at an up -> they stay down (the up fails as a failed up does: the service ends); no clock
 * at a down -> said, and they still go down. No new kind of write; reads of the TLMM's input bits only.
 */
static uint32_t snd_clkfirst;
static bool snd_clk_late;               /* level B waits for C1's clock (audio_tone sets it, tone_play runs it) */

static bool
au_clock_runs(void)
{
	unsigned sck = 0, ws = 0, n = 1000;

	if (amp_tlmm == 0) {
		amp_tlmm = ml_io_map(AMP_TLMM_PHYS, AMP_TLMM_SIZE);
	}
	if (amp_tlmm == 0) {
		return false;
	}
	for (unsigned i = 0; i < n; i++) {
		sck += rd(AMP_IO(au_pins_n[0])) & 1;
		ws += rd(AMP_IO(au_pins_n[3])) & 1;
	}
	return sck > 0 && sck < n && ws > 0 && ws < n;
}

static bool
snd_amps(bool up)
{
	if (snd_clkfirst != 0 && !au_clock_runs()) {
		say("snd: icesnd_clkfirst=1: no TDM clock at the amplifiers' %s\n", up ? "up: they stay down" : "down");
		if (up) {
			return false;
		}
	}
	return tone_amps_power(up);
}
#if XNU_TARGET_OS_OSX
extern volatile uint32_t iceland_audio_dev_running;     /* bit 0: the audio server runs the speaker engine */
#endif

/* true while the audio server's speaker engine runs and icesnd_iogate allows it (never under QEMU) */
static inline bool
snd_io_running(void)
{
#if XNU_TARGET_OS_OSX
	return (iceland_audio_dev_running & 1) != 0;
#else
	return false;
#endif
}

/*
 * Fedora's first stage, the speakers' protection from what they cannot play: high-pass 150 Hz, 4th order, as its two
 * biquads (Q 0.541 and 1.307, 48 kHz; the usual cookbook form). Integers: coefficients Q30, samples and states Q12, each
 * section's output held to +-2^29 (a full-scale 150 Hz square overshoots by 5.3 dB: 2^28). Checked against the float
 * response and for silence in -> silence out by scratchpad w4-audio/v09-hp.py, which runs this arithmetic.
 * icesnd_hp=0 turns it off (a measurement of the path alone).
 */
static const int64_t snd_hp_q30[2][5] = {       /* b0, b1, b2, a1, a2 */
	{ 1054503587, -2109007175, 1054503587, -2108803890, 1035468636 },
	{ 1065634382, -2131268765, 1065634382, -2131063334, 1057732371 },
};
static int64_t snd_hp_state[2][2][4];           /* channel, section: x1, x2, y1, y2 */

static int32_t
snd_hp(uint32_t channel, int32_t sample)
{
	int64_t x = (int64_t)sample << 12;

	for (unsigned s = 0; s < 2; s++) {
		int64_t *z = snd_hp_state[channel][s];
		const int64_t *k = snd_hp_q30[s];
		int64_t y = (k[0] * x + k[1] * z[0] + k[2] * z[1] - k[3] * z[2] - k[4] * z[3] + (1ll << 29)) >> 30;

		y = y > (1ll << 29) ? (1ll << 29) : y < -(1ll << 29) ? -(1ll << 29) : y;
		z[1] = z[0];
		z[0] = x;
		z[3] = z[2];
		z[2] = y;
		x = y;
	}
	return (int32_t)((x + 2048) >> 12);
}

/*
 * ---- P123-97: the tone the owner chose in his own Linux on this tablet (icesnd_tone=1, built in; 0 = as before) ------------
 * What its speaker sink does to every sound (62-iceland-speakers.conf of iceland-device, the "stock" tone: his choice of 17 Oct
 * 2026 after listening; only that file's numbers are used), in whole numbers, for the built-in speakers only:
 *   filters     each channel: the 150 Hz high-pass (as snd_hp), then the curve fitted to the tablet's original system: a
 *               high-pass at 228 Hz, cuts at 280 Hz, 612 Hz, 3.9 kHz and 9.1 kHz, a shelf of -22 dB from 2.5 kHz up
 *   compressor  one for both channels: 2.5:1 over -24 dBFS with a knee of +-8 dB, 9 dB of make-up, on the mean of an RMS
 *               (5.3 ms) and a peak follower, 11.7 ms up and 199 ms down (what Linux makes of the file's 10 and 200 ms)
 *   limiter     5.5 ms ahead: its gain has come down, by a ramp of 5 ms, when a peak comes out, and goes up over 250 ms. Its
 *               ceiling is the cap: 13045 = -8.0 dBFS as before, not Linux's -1 dBFS; icesnd_cap=29204 with icesnd_loud=1 on
 *               a line is that one. A cap below 13045 takes everything down with it, as before.
 *   volume      last (IcelandAudioDevice.cpp leaves it to this: iceland_snd_volume): 480 frames from one gain to the next and
 *               the dither its own code has. In front of the compressor it would make the level pump.
 * So quiet sound comes out up to 8 dB louder than the old path's flat -8 dB; no sample is louder than the old ceiling. Old
 * path = the high-pass, the flat -8 dB and the clamp: kern.icesnd_tone=0 goes back to it at once (a 21 ms cross-fade), for the ear.
 * Method: the usual forms (biquads, a soft-knee compressor, a look-ahead limiter); that a compressor belongs in front of
 * the volume: UniXNU/UniXNU-sheng PR 162 / 188 (BSD-2-Clause-Patent). Numbers: runs/surv10g/p123/sound/host/t97/gen.py from
 * the file. The same code runs on the PC against a floating-point model of the Linux chain (t97.c).
 */
/* TONE97-BEGIN */
#define TN_FILTERS              9
#define TN_CHUNK                24u             /* the limiter's step: 0.5 ms */
#define TN_LOOK                 11u             /* steps it looks ahead */
#define TN_BOX                  10u             /* steps its gain is the mean of: the ramp */
#define TN_ONE                  (1u << 30)
#define TN_MIX                  1024            /* frames from the old path to the new one (kern.icesnd_tone) */
#define TN_CLAMP(v, m)          ((v) > (m) ? (m) : (v) < -(m) ? -(m) : (v))
static const int32_t tn_bq[TN_FILTERS][5] = {  /* b0, b1, b2, a1, a2; 26 fraction bits */
	{ 65906474, -131812948, 65906474, -131800243, 64716790 },       /* high-pass 150 Hz, Q 0.541 */
	{ 66602149, -133204298, 66602149, -133191458, 66108273 },       /* high-pass 150 Hz, Q 1.307 */
	{ 65293187, -130586374, 65293187, -130557290, 63506594 },       /* high-pass 228 Hz, Q 0.541 */
	{ 66336640, -132673280, 66336640, -132643732, 65593965 },       /* high-pass 228 Hz, Q 1.307 */
	{ 65149669, -128401010, 63337511, -128401010, 61378316 },       /* 279.8 Hz, Q 0.73, -10 dB */
	{ 63924157, -126064533, 62546514, -126064533, 59361808 },       /* 612.4 Hz, Q 1.55, -15 dB */
	{ 7251384, -8491548, 3084266, -117588134, 52323371 },           /* high shelf 2515.6 Hz, Q 0.707, -22 dB */
	{ 46566493, -73427769, 37680257, -73427769, 17137885 },         /* 3914.3 Hz, Q 0.98, -15 dB */
	{ 60755883, -42107986, 52510466, -42107986, 46157484 },         /* 9090.1 Hz, Q 4, -8.1 dB */
};
#define TN_ATTACK               29800u          /* 1 - exp(-1 / 562.5), 24 fraction bits */
#define TN_RELEASE              1754u           /* 1 - exp(-1 / 9562.5) */
#define TN_LIM_RELEASE          2145338u        /* 1 - exp(-24 / 12000), 30 fraction bits */
/* the compressor's gain with the make-up (24 fraction bits) at 512 .. 131072 of 32768, 16 points an octave */
static const uint32_t tn_gain[129] = {
	47284619, 47284619, 47284619, 47284619, 47284619, 47284619, 47284619, 47284619, 47284619, 47284619, 47283727, 47266508,
	47229185, 47173931, 47102666, 47017092, 46918725, 46688860, 46422243, 46126248, 45806850, 45468917, 45116440, 44752704,
	44380425, 44001856, 43618873, 43233036, 42845653, 42457813, 42070428, 41684261, 41299950, 40538927, 39790611, 39057212,
	38340179, 37640412, 36958404, 36294355, 35648250, 35019915, 34409065, 33815333, 33238299, 32677504, 32132468, 31602698,
	31087698, 30100030, 29165593, 28280694, 27441861, 26651049, 25917450, 25235341, 24599095, 24003904, 23445628, 22920686,
	22425961, 21958723, 21516574, 21097396, 20699311, 19959908, 19286987, 18671350, 18105473, 17583135, 17099140, 16649116,
	16229350, 15836670, 15468346, 15122014, 14795616, 14487354, 14195645, 13919091, 13656452, 13168628, 12724666, 12318497,
	11945158, 11600543, 11281225, 10984320, 10707378, 10448306, 10205302, 9976808, 9761466, 9558089, 9365633, 9183175,
	9009898, 8688054, 8395148, 8127177, 7880865, 7653504, 7442833, 7246949, 7064235, 6893311, 6732989, 6582239,
	6440166, 6305987, 6179013, 6058636, 5944316, 5731978, 5538732, 5361937, 5199432, 5049429, 4910439, 4781203,
	4660657, 4547889, 4442116, 4342658, 4248925, 4160400, 4076628, 3997209, 3921786,
};

/* the look-ahead limiter: samples with 12 fraction bits, gains with 30 */
struct snd_limiter {
	int32_t late[TN_LOOK * TN_CHUNK][2];    /* the last 5.5 ms */
	uint32_t need[TN_LOOK];                 /* the gain each of the last steps' peak allows */
	uint32_t hold[TN_BOX];                  /* the least of them, held and let go slowly */
	uint32_t at, box, peak, held, next, least;
	int32_t gain, slope;
};

static void
lim_reset(struct snd_limiter *m)
{
	bzero(m, sizeof(*m));
	for (unsigned i = 0; i < TN_LOOK; i++) {
		m->need[i] = TN_ONE;
	}
	for (unsigned i = 0; i < TN_BOX; i++) {
		m->hold[i] = TN_ONE;
	}
	m->held = m->next = m->least = TN_ONE;
	m->gain = (int32_t)TN_ONE;
}

/*
 * A step is in. The gain at the end of the next one: the mean of the last ten holds, each the least of eleven steps' needs, so
 * a step's samples leave (eleven steps after they came) with a gain that is at no moment above what their peak allows.
 */
static void
lim_step(struct snd_limiter *m, uint32_t limit)
{
	uint32_t low = TN_ONE;
	uint64_t sum = 0;

	m->need[m->at / TN_CHUNK - 1] = m->peak <= limit ? TN_ONE : (uint32_t)(((uint64_t)limit << 30) / m->peak);
	m->peak = 0;
	for (unsigned i = 0; i < TN_LOOK; i++) {
		low = LESSER(low, m->need[i]);
	}
	m->held = low < m->held ? low : m->held + (uint32_t)(((uint64_t)(low - m->held) * TN_LIM_RELEASE) >> 30);
	m->hold[m->box] = m->held;
	m->box = (m->box + 1) % TN_BOX;
	for (unsigned i = 0; i < TN_BOX; i++) {
		sum += m->hold[i];
	}
	m->gain = (int32_t)m->next;             /* (the slope is rounded) */
	m->next = (uint32_t)(sum / TN_BOX);
	m->slope = ((int32_t)m->next - m->gain) / (int32_t)TN_CHUNK;
	m->least = LESSER(m->least, m->next);
}

/* one frame in, the one of 5.5 ms ago out: at no time above limit */
static inline void
lim_frame(struct snd_limiter *m, uint32_t limit, int32_t s[2])
{
	int32_t *d = m->late[m->at], a = d[0], b = d[1];

	d[0] = s[0];
	d[1] = s[1];
	m->peak = GREATER(m->peak, (uint32_t)(s[0] < 0 ? -s[0] : s[0]));
	m->peak = GREATER(m->peak, (uint32_t)(s[1] < 0 ? -s[1] : s[1]));
	m->gain += m->slope;
	s[0] = (int32_t)(((int64_t)a * m->gain) >> 30);
	s[1] = (int32_t)(((int64_t)b * m->gain) >> 30);
	if (++m->at % TN_CHUNK == 0) {
		lim_step(m, limit);
		if (m->at == TN_LOOK * TN_CHUNK) {
			m->at = 0;
		}
	}
}

struct snd_tone {
	int64_t z[2][TN_FILTERS + 1][2];        /* a channel's samples between the filters, the last two (16 fraction bits) */
	uint64_t sq[64], sq_sum, sq_now;        /* the RMS window: 64 sums of four squares */
	uint64_t rms, env_rms, env_peak;        /* 20 fraction bits */
	uint32_t n, seed;
	int32_t comp, comp_to, comp_step, mix;
	uint32_t comp_least, vol, vol_to, vol_left;
	int32_t vol_step;
	struct snd_limiter lim;
};

static void
tone_reset(struct snd_tone *t)
{
	bzero(t, sizeof(*t));
	lim_reset(&t->lim);
	t->comp = t->comp_to = (int32_t)tn_gain[0];
	t->comp_least = tn_gain[0];
	t->mix = TN_MIX;
	t->seed = 0x2545f491u;
}

/* a sample through one channel's filters; *old: what the first two, the old path's high-pass, make of it */
static inline int64_t
tn_filter(int64_t z[TN_FILTERS + 1][2], int64_t x, int64_t *old)
{
	for (unsigned s = 0; s < TN_FILTERS; s++) {
		const int32_t *k = tn_bq[s];
		int64_t y = (k[0] * x + k[1] * z[s][0] + k[2] * z[s][1] - k[3] * z[s + 1][0] - k[4] * z[s + 1][1] + (1 << 25)) >> 26;

		z[s][1] = z[s][0];
		z[s][0] = x;
		x = TN_CLAMP(y, 1ll << 33);     /* 12 dB over full scale: the products above stay inside 63 bits */
		if (s == 1) {
			*old = x;
		}
	}
	z[TN_FILTERS][1] = z[TN_FILTERS][0];
	z[TN_FILTERS][0] = x;
	return x;
}

static inline void
tn_follow(uint64_t *e, uint64_t to)
{
	if (to > *e) {
		*e += ((to - *e) * TN_ATTACK) >> 24;
	} else {
		*e -= ((*e - to) * TN_RELEASE) >> 24;
	}
}

/* the compressor's gain at the level e (20 fraction bits) */
static inline uint32_t
tn_comp(uint64_t e)
{
	unsigned n;
	uint32_t i;

	if (e < 512ull << 20) {
		return tn_gain[0];
	}
	if (e >= 131072ull << 20) {
		return tn_gain[128];
	}
	n = 63 - (unsigned)__builtin_clzll(e);  /* 29 .. 36 */
	i = (n - 29) * 16 + (uint32_t)((e >> (n - 4)) & 15);
	return tn_gain[i] - (uint32_t)(((uint64_t)(tn_gain[i] - tn_gain[i + 1]) * ((e >> (n - 14)) & 1023)) >> 10);
}

/* `frames' frames of pcm, in place: the whole chain; cap: no sample above it; vol: the volume (24 fraction bits); on: the tone */
static void
tone_run(struct snd_tone *t, int16_t *pcm, uint32_t frames, uint32_t cap, uint32_t vol, bool on)
{
	const uint32_t top = GREATER(cap, (uint32_t)SND_CAP_STOCK);
	/* (2: the dither's room.) The old path has no limiter, only the clamp below: there the limiter lets everything through */
	const uint32_t limit = on ? (top - 2) << 12 : 0x7fffffffu;
	const int64_t flat = (int64_t)(((uint64_t)top << 24) / 32767);
	int64_t in = 0, tail = 0;

	vol = cap < top ? (uint32_t)((uint64_t)vol * cap / top) : vol;
	if (vol != t->vol_to) {
		t->vol_to = vol;
		t->vol_left = 480;
		t->vol_step = (int32_t)((int64_t)vol - t->vol) / 480;
	}
	for (uint32_t f = 0; f < frames; f++, pcm += 2) {
		int64_t w[2], old[2], v[2];
		uint64_t level;
		int32_t s[2];

		in |= pcm[0] | pcm[1];
		w[0] = tn_filter(t->z[0], pcm[0] * 65536ll, &old[0]);
		w[1] = tn_filter(t->z[1], pcm[1] * 65536ll, &old[1]);

		/* the louder channel's level, its followers every frame, the gain every fourth, reached over the next four */
		level = (uint64_t)GREATER(w[0] < 0 ? -w[0] : w[0], w[1] < 0 ? -w[1] : w[1]);
		t->sq_now += (level >> 8) * (level >> 8);
		tn_follow(&t->env_rms, t->rms);
		tn_follow(&t->env_peak, level << 4);
		if ((++t->n & 3) == 0) {
			uint64_t *q = &t->sq[(t->n >> 2) & 63];

			t->sq_sum += t->sq_now - *q;
			*q = t->sq_now;
			t->sq_now = 0;
			t->rms = (uint64_t)mic_isqrt(t->sq_sum >> 8) << 12;
			t->comp = t->comp_to;
			t->comp_to = (int32_t)tn_comp((t->env_rms + t->env_peak) / 2);
			t->comp_step = (t->comp_to - t->comp) / 4;
			t->comp_least = LESSER(t->comp_least, (uint32_t)t->comp_to);
		}
		t->comp += t->comp_step;
		t->mix = on ? LESSER(t->mix + 1, TN_MIX) : GREATER(t->mix - 1, 0);
		for (unsigned c = 0; c < 2; c++) {
			v[c] = (w[c] * t->comp) >> 28;
			if (t->mix != TN_MIX) {         /* the old path, or on the way to or from it */
				v[c] = (v[c] * t->mix + ((old[c] * flat) >> 28) * (TN_MIX - t->mix)) >> 10;
			}
			s[c] = (int32_t)TN_CLAMP(v[c], 1ll << 30);
			tail |= v[c] < 0 ? -v[c] : v[c];
		}
		lim_frame(&t->lim, limit, s);
		if (t->vol_left != 0) {
			t->vol = --t->vol_left == 0 ? t->vol_to : (uint32_t)((int64_t)t->vol + t->vol_step);
		}
		for (unsigned c = 0; c < 2; c++) {
			int64_t p = (int64_t)s[c] * t->vol, o;

			t->seed ^= t->seed << 13;
			t->seed ^= t->seed >> 17;
			t->seed ^= t->seed << 5;
			if (p != 0) {                   /* (silence stays silence) */
				p += ((int64_t)(t->seed & 0xffff) - (int64_t)(t->seed >> 16)) * (1 << 20);
			}
			o = (p + (1ll << 35)) >> 36;
			pcm[c] = (int16_t)TN_CLAMP(o, (int64_t)cap);
		}
	}
	/* nothing came in and what is left of it is below half a step of 16 bits: exact silence from here on */
	if (in == 0 && tail < 1 << 11) {
		bzero(t->z, sizeof(t->z));
		bzero(t->lim.late, sizeof(t->lim.late));
		t->vol = t->vol_to;
		t->vol_left = 0;
	}
}

/*
 * The chain on four made-up pieces (a sine, a square wave, noise at full scale, silence) in the piece's own memory before the
 * first sound: the sum of all it gives is the one the same code gave on the PC, where it was compared with Linux's chain.
 */
#define TN_SUM                  0xc189188du
static uint32_t
tone_sum(struct snd_tone *t, int16_t *pcm)
{
	uint32_t sum = 2166136261u, x = 1;

	tone_reset(t);
	for (uint32_t n = 0; n < 4096; n++) {
		const uint32_t f = n % 1024, k = (n * 11u) % 1200u;
		const int32_t q = k <= 300 ? tone_q[k] : k <= 600 ? tone_q[600 - k] : k <= 900 ? -tone_q[k - 600] : -tone_q[1200 - k];

		x ^= x << 13;
		x ^= x >> 17;
		x ^= x << 5;
		pcm[2 * f] = (int16_t)(n < 1024 ? q : n < 2048 ? (n / 200 % 2 ? 32767 : -32768) : n < 3072 ? (int32_t)(x >> 16) - 32768 : 0);
		pcm[2 * f + 1] = (int16_t)(n < 2048 ? -q / 2 : n < 3072 ? (int32_t)(x & 0xffff) - 32768 : 0);
		if (f == 1023) {
			tone_run(t, pcm, 1024, SND_CAP_STOCK, n < 2048 ? 1u << 24 : 1u << 23, true);
			for (unsigned i = 0; i < 2048; i++) {
				sum = (sum ^ (uint16_t)pcm[i]) * 16777619u;
			}
		}
	}
	bzero(pcm, 4096);
	tone_reset(t);
	return sum;
}
/* TONE97-END */

/* the built-in speakers' volume as macOS set it (24 fraction bits); true: it is applied here, after the tone curve */
static volatile uint32_t snd_dev_vol = 1u << 24;
static volatile bool snd_vol_here;

bool iceland_snd_volume(uint32_t q24);
bool
iceland_snd_volume(uint32_t q24)
{
	snd_dev_vol = q24;
	return snd_vol_here;
}

/*
 * What the device adds to the latency it tells macOS (pictures wait for it): four pieces from its ring to the end of the DSP's
 * queue (host/sim/sim97.c: 83 to 86 ms on average, with the cushion below) and the limiter's 5.5 ms. With icesnd_tone=0 none,
 * as before (47 to 55 ms that nobody was told of).
 */
uint32_t iceland_snd_latency(void);
uint32_t
iceland_snd_latency(void)
{
	uint32_t w = 1;

	(void)PE_parse_boot_argn("icesnd_tone", &w, sizeof(w));
	return w == 1 ? 4 * SND_PIECE_FRAMES + TN_LOOK * TN_CHUNK : 0;
}

/* kern.icesnd_tone: 1 the tone curve plays, 0 the old path does; written by root it changes over at once (with icesnd_tone=1) */
static volatile int ice_snd_tone;

static int
snd_tone_sysctl(__unused struct sysctl_oid *oidp, __unused void *arg1, __unused int arg2, struct sysctl_req *req)
{
	int want = 0, changed = 0, error = sysctl_io_number(req, ice_snd_tone, sizeof(int), &want, &changed);

	if (error == 0 && changed) {
		if (!snd_vol_here) {
			return ENOTSUP;         /* icesnd_tone=0 on the line (or no sound service): there is no curve to turn on */
		}
		ice_snd_tone = want != 0;
	}
	return error;
}
SYSCTL_PROC(_kern, OID_AUTO, icesnd_tone, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, 0, 0, snd_tone_sysctl, "I",
    "iceland speakers' tone curve on");

static volatile uint64_t snd_last_us;   /* now_us() of the latest write into the ring */
static uint32_t snd_vol_q15 = 32768, snd_vol_gen;       /* 21v: iOS's volume as a Q15 gain on top of the cap */
static bool snd_vol_known;

static uint64_t
snd_last_write_us(void)
{
	return snd_last_us;
}

static uint32_t
snd_sink(const int16_t *frames, uint32_t count)
{
	uint32_t taken = 0;

	snd_last_us = now_us();
	lck_mtx_lock(&snd_lock);
	while (snd_ring != NULL && taken < count && snd_head - snd_tail < SND_RING_FRAMES) {
		uint32_t at = (uint32_t)(snd_head % SND_RING_FRAMES);

		snd_ring[2 * at] = frames[2 * taken];
		snd_ring[2 * at + 1] = frames[2 * taken + 1];
		snd_head++;
		taken++;
	}
	snd_lost += count - taken;
	lck_mtx_unlock(&snd_lock);
	hakios_iceland_ipcc_dsp_kick();         /* DSP1: a sleeping sound service looks at once (nothing without icedsp_irq) */
	return taken;
}

/*
 * Sample n of a self-test tone at full scale. icesnd_trill=1 (the default since tablet run w4-audio-r4d): 440 Hz and
 * 600 Hz in turn, 125 ms each (6000 frames: whole cycles of both, so the phase runs on), instead of one steady 440 Hz.
 * The PC microphone's records of two runs have each 1 s tone as 0.35 s, 0.8 s of nothing and 0.1 s, while the DSP took the
 * pieces evenly: what a noise suppressor makes of a steady tone, most likely. A tone that changes four times a second gives
 * it nothing steady. 10 ms fades at both ends, as the tone.
 */
static int32_t
snd_test_sample(uint32_t n)
{
	uint32_t step = ((n / 6000u) & 1) ? 15u : 11u, k = ((n % 6000u) * step) % 1200u;
	int32_t v = k <= 300 ? tone_q[k] : k <= 600 ? tone_q[600 - k] : k <= 900 ? -tone_q[k - 600] : -tone_q[1200 - k];

	if (n < TONE_FADE) {
		v = v * (int32_t)n / (int32_t)TONE_FADE;
	} else if (n >= TONE_FRAMES - TONE_FADE) {
		v = v * (int32_t)(TONE_FRAMES - 1 - n) / (int32_t)TONE_FADE;
	}
	return v;
}

/* the cap the line asks for, as the rules allow it (boot arguments only: nothing is touched) */
static uint32_t
snd_cap_wanted(bool tell)
{
	uint32_t loud = 0, cap = SND_CAP_DEFAULT;

	/*
	 * round 5b (owner, 16 Nov ~11:00: loud volume allowed again, never above stock): icesnd_loud=1 alone means the
	 * stock level, SND_CAP_STOCK; icesnd_cap=N beside it still sets another cap, up to the hard ceiling.
	 */
	PE_parse_boot_argn("icesnd_loud", &loud, sizeof(loud));
	if (loud == 1) {
		cap = SND_CAP_STOCK;
	}
	PE_parse_boot_argn("icesnd_cap", &cap, sizeof(cap));
	if (cap == 0 || cap > (uint32_t)SND_CAP_LOUD_MAX || (cap > (uint32_t)SND_CAP_DEFAULT && loud != 1)) {
		if (tell) {
			say("snd: icesnd_cap %u REFUSED (%s): the cap stays %d (-20.0 dBFS)\n", cap, cap == 0 ? "zero" :
			    cap > (uint32_t)SND_CAP_LOUD_MAX ? "above the hard ceiling, 29204 = -1.0 dBFS" :
			    "above -20 dBFS needs icesnd_loud=1, the owner's go", SND_CAP_DEFAULT);
		}
		cap = SND_CAP_DEFAULT;
	}
	return cap;
}

/* for IcelandAudio's first line (QEMU has no DSP: the cap this line would get is shown there too) */
uint32_t iceland_snd_cap(void);
uint32_t
iceland_snd_cap(void)
{
	return snd_cap_wanted(false);
}

static void
snd_args(void)
{
	PE_parse_boot_argn("icesnd_hp", &snd_hp_on, sizeof(snd_hp_on));
	PE_parse_boot_argn("icesnd_clkfirst", &snd_clkfirst, sizeof(snd_clkfirst));      /* CH2 item 3 */
	PE_parse_boot_argn("icesnd", &snd_wanted, sizeof(snd_wanted));
	PE_parse_boot_argn("icesnd_secs", &snd_secs, sizeof(snd_secs));
	PE_parse_boot_argn("icesnd_selftest", &snd_selftest, sizeof(snd_selftest));
	PE_parse_boot_argn("iceamp_stat", &amp_stat, sizeof(amp_stat));
	snd_secs = snd_secs == 0 ? 0 : snd_secs < 10 ? 10 : snd_secs > 3600 ? 3600 : snd_secs;
	{
		/* w4 (macOS): the service ends 12 s before reset-after's end of the run (10 s from now at the earliest), so the
		 * amplifiers are down, the graphs closed and bank 7 put back by this thread, in order, before the stop hook's 8 s */
		uint32_t end = 0, up = (uint32_t)(now_us() / 1000000ull);

		snd_end = PE_parse_boot_argn("reset-after", &end, sizeof(end)) && end != 0 ? (end > up + 22 ? end - 12 : up + 10) : 0;
	}
	snd_cap = snd_cap_wanted(true);
}

/* P123-95: true once the service, begun at t0, is over: its own limit (icesnd_secs), or the run's end */
static bool
snd_over(uint64_t t0)
{
	uint64_t now = now_us();

	return (snd_secs != 0 && now - t0 >= (uint64_t)snd_secs * 1000000ull) ||
	    (snd_end != 0 && now >= (uint64_t)snd_end * 1000000ull);
}

/*
 * P123-95: the sound service (or its start) has just ended: does it start again? Only after a failure -- a GPR call refused
 * or not answered, an SMMU fault, an amplifier that did not come up: everything is muted, closed and put back by then --
 * and never after an amplifier alarm: that one keeps the speakers off until the next start of the system; nor after a crash of
 * the DSP, which nothing here starts again. At most
 * icesnd_retry times (3 built in, 0 = never, as before), after 2, 10 and 60 s; a run of ten minutes counts as a repair and
 * the count begins anew. `began': when the run that ended was started. Returns the uptime (us) of the next start, or 0.
 */
static uint64_t
snd_again(uint64_t began)
{
	static const uint8_t pause_s[3] = { 2, 10, 60 };
	uint32_t most = 3, pause;
	uint64_t now = now_us();

	if (snd_wanted != 1 || snd_how == SND_ASKED || g_broken || adsp_stop_req) {
		return 0;
	}
	PE_parse_boot_argn("icesnd_retry", &most, sizeof(most));
	most = LESSER(most, 3u);
	if (now - began >= 600000000ull) {
		snd_tries = 0;
	}
	if (snd_how == SND_ALARM || dsp_fatal() || snd_tries >= most) {
		say("snd: SOUND STAYS OFF until the next start of the system (%s)\n", snd_how == SND_ALARM ?
		    "an amplifier alarm: never started again after one" : dsp_fatal() ? "the DSP has crashed" : most == 0 ?
		    "icesnd_retry=0" : "every new start failed");
		return 0;
	}
	pause = pause_s[snd_tries];
	if (snd_end != 0 && now + (pause + 20ull) * 1000000ull > (uint64_t)snd_end * 1000000ull) {
		return 0;                       /* the run ends first */
	}
	snd_tries++;
	say("snd: the service starts again in %u s (new start %u of %u)\n", pause, snd_tries, most);
	return now + pause * 1000000ull;
}

/*
 * ---- P123-96: the microphone beside the speakers (icemic_od=1, built in; 0: "Mic" gives silence, as before) -----------------
 * The bottom microphone (AMIC1, the one the owner's Linux uses) is macOS's "Mic". Nothing of its path runs until the audio
 * server starts the device's IO (iceland_mic_io); 2 s after its end all of it is put back. Who may hear it is macOS's to
 * decide, as on every Mac: its samples go to the audio server and nowhere else. Two threads share the work, so that the
 * speakers never wait for the microphone:
 *   mic_main   one per recording: every register of the path and every wait (up in about half a second, down in a quarter). It
 *              does not touch GLINK: its GPR packets go, one at a time, into mic_box;
 *   mic_pass   a look in each pass of the sound service's loop, which owns GLINK: it sends what lies in mic_box and gives the
 *              answer back (gpr_rx knows it by its token), takes each filled buffer (80 ms), adds 14 dB under a limiter, as
 *              Linux does for its programs, and puts it into the ring msv_take reads.
 * The DSP gets a second window (64 KB behind the speakers' own, the same bank 7, a map handle of its own), other graphs and
 * another GPR port: nothing of the speakers' is changed. What goes wrong ends the recording, never the speakers: a step the DSP
 * refuses or does not answer in 2 s, no buffer for 3 s, a fault in the bank outside the speakers' window (it is cleared). Then
 * "Mic" gives silence, one line says why, and the next recording tries again; after three in a row that gave no sound, or a crash
 * of the DSP, none does until the next start of the system.
 */
#define MIC_KEEP_US             2000000ull      /* up this long after a recording: programs stop and start in a row */
#define MIC_GAIN                20529           /* 14 dB, 12 fraction bits (61-iceland-mic-gain.conf) */
#define MIC_LIMIT               (29205u << 12)  /* -1 dBFS, there too; the release of 250 ms is the speakers' limiter's */
#define MIC_LINES               20u             /* recordings of a boot that get their two lines; failures always do */
enum { BOX_FREE, BOX_POSTED, BOX_SENT, BOX_DONE };
static struct {
	volatile uint32_t state;        /* POSTED and FREE by the microphone's thread, SENT and DONE by the loop */
	const uint32_t *pkt;
	uint32_t len, opcode, rsp, word, lost;
	int32_t status;
	uint64_t sent_us;
} mic_box;
static bool mic_od;                     /* icemic_od=1, looked up as the sound service starts */
static volatile uint32_t mic_want;      /* the number of the recording macOS has running; 0: none */
static volatile bool mic_run, mic_stop; /* a thread is there; it shall end */
static uint32_t mic_tried, mic_fails, mic_opens, mic_failed;
static int mic_rms = -99;               /* the latest recording's, dBFS */
static struct snd_limiter *mic_lim;
static struct gchan *mic_apps;
static bool mic_seen;                   /* the loop: a recording's path was there at its last look at the bank */
static uint64_t mic_look_us;            /* ... and when the next one is due */

static bool
mic_od_on(void)
{
	uint32_t w = 1;

	(void)PE_parse_boot_argn("icemic_od", &w, sizeof(w));
	return w == 1;
}

/* macOS begins (on) or has ended a recording from "Mic": IcelandAudioDevice.cpp's StartIO, before its engine runs, and StopIO */
void iceland_mic_io(bool on);
void
iceland_mic_io(bool on)
{
	static uint32_t n;

	if (on) {
		msv_primed = false;             /* what came before this moment is not for this recording */
		msv_read = __atomic_load_n(&msv_written, __ATOMIC_ACQUIRE);
		n = n == 0xffffffffu ? 1 : n + 1;
	}
	__atomic_store_n(&mic_want, on ? n : 0, __ATOMIC_RELEASE);
	hakios_iceland_ipcc_dsp_kick();         /* DSP1: a sound service asleep on the doorbell looks at once */
}

/* frames from the microphone to what the device reads: two of the DSP's 80 ms buffers (msv_take), the limiter's 5.5 ms */
uint32_t iceland_mic_latency(void);
uint32_t
iceland_mic_latency(void)
{
	return mic_od_on() ? 2 * R2_PERIOD / 2 + TN_LOOK * TN_CHUNK : 0;
}

/* for the device's self-test: recordings opened and failed so far, the latest one's level */
void iceland_mic_stats(uint32_t *opens, uint32_t *fails, int *rms);
void
iceland_mic_stats(uint32_t *opens, uint32_t *fails, int *rms)
{
	*opens = mic_opens;
	*fails = mic_failed;
	if (rms != NULL) {
		*rms = mic_rms;
	}
}

bool iceland_snd_is_live(void);
bool
iceland_snd_is_live(void)
{
	return ice_snd_live != 0;
}

/* the microphone's thread: a packet (its token in pkt[4]) sent by the loop; opcode 0: no answer is waited for */
static int32_t
mic_ask(uint32_t *pkt, uint32_t len, uint32_t opcode, uint32_t rsp, uint32_t *word)
{
	int32_t status;

	if (mic_dead()) {
		return -1;                      /* (nobody would answer) */
	}
	mic_box.pkt = pkt;
	mic_box.len = len;
	mic_box.opcode = opcode;
	mic_box.rsp = rsp;
	__atomic_store_n(&mic_box.state, BOX_POSTED, __ATOMIC_RELEASE);
	while (__atomic_load_n(&mic_box.state, __ATOMIC_ACQUIRE) != BOX_DONE) {
		if (mic_left) {
			return -1;
		}
		sleep_ms(1);
	}
	status = mic_box.status;
	if (word != NULL) {
		*word = mic_box.word;
	}
	__atomic_store_n(&mic_box.state, BOX_FREE, __ATOMIC_RELEASE);
	return status;
}

/* gpr_call2 on that thread; the tokens are its own (0x4d......; the speakers' and the DP stream's calls have 0 and 1) */
static int32_t
mic_gpr(uint32_t src, uint32_t port, uint32_t opcode, const void *p, uint32_t len, uint32_t rsp)
{
	static uint32_t n;
	uint32_t pkt[GPR_PKT / 4], size = gpr_make((uint8_t *)pkt, src, port, opcode, p, len);

	pkt[4] = 0x4d000000u | (++n & 0xffffffu);
	return size != 0 ? mic_ask(pkt, size, opcode, rsp, NULL) : -1;
}

/* the loop: an answer that is for mic_box (gpr_rx asks for every one); a DSP that gave the token back as 0 is understood too */
static bool
mic_box_answer(uint32_t token, uint32_t opcode, uint32_t w0, uint32_t w1)
{
	/* (mic_left: the thread that was left to itself may be gone by now, and the packet with it: it lies on its stack) */
	if (mic_left || mic_box.state != BOX_SENT || !(opcode == mic_box.rsp || (opcode == GPR_BASIC_RSP_RESULT && w0 ==
	    mic_box.opcode)) || !(token == mic_box.pkt[4] || (token == 0 && !gpr_waits))) {
		return (token >> 24) == 0x4d;           /* (one that came too late: nobody's any more) */
	}
	mic_box.word = opcode == mic_box.rsp ? w0 : 0;
	mic_box.status = opcode == 0x02001001u ? 0 : (int32_t)w1;       /* (a map's answer is its handle, nothing more) */
	__atomic_store_n(&mic_box.state, BOX_DONE, __ATOMIC_RELEASE);
	return true;
}

/* the loop: the packet in mic_box goes out; no answer in 2 s (0.2 s after a first silence, or when the run ends): -1 */
static void
mic_box_serve(struct gchan *apps)
{
	switch (__atomic_load_n(&mic_box.state, __ATOMIC_ACQUIRE)) {
	case BOX_POSTED:
		mic_box.sent_us = now_us();
		mic_box.status = -1;
		if (!mic_dead() && g_tx_data(apps, mic_box.pkt, mic_box.len)) {
			mic_box.status = 0;
			if (mic_box.opcode != 0) {
				__atomic_store_n(&mic_box.state, BOX_SENT, __ATOMIC_RELEASE);
				break;
			}
		}
		__atomic_store_n(&mic_box.state, BOX_DONE, __ATOMIC_RELEASE);
		break;
	case BOX_SENT:
		if (mic_dead() || now_us() - mic_box.sent_us > (mic_box.lost != 0 || adsp_stop_req ? 200000ull : 2000000ull)) {
			mic_box.lost++;
			mic_box.status = -1;
			__atomic_store_n(&mic_box.state, BOX_DONE, __ATOMIC_RELEASE);
		}
		break;
	default:
		break;
	}
}

/* the loop: the DSP's filled buffers into the ring, each back to the DSP; while the path goes down they are dropped */
static void
mic_take(struct gchan *apps)
{
	while (mic_rd_out != mic_rd_in) {
		const uint32_t k = mic_rd_out % 32, slot = mic_rd_ring[k].token, off = mic_rd_ring[k].offset,
		    size = mic_rd_ring[k].size;
		const vm_offset_t buf = c2.buf + C2_BUF_SIZE + (vm_offset_t)slot * R2_PERIOD;
		const uint64_t at = msv_written;
		const int16_t *pcm = (const int16_t *)(buf + off);
		uint32_t w[R2_READ_WORDS];

		mic_rd_out++;
		if (!__atomic_load_n(&msv_live, __ATOMIC_ACQUIRE)) {
			continue;
		}
		if (slot >= R2_PERIODS || mic_rd_ring[k].lsw != (uint32_t)(C2_IOVA + C2_BUF_SIZE + slot * R2_PERIOD) ||
		    mic_rd_ring[k].status != 0 || off > R2_PERIOD || size > R2_PERIOD - off || (off & 1)) {
			if (r2.bad == 0) {
				micsay("bad capture buffer: slot %u lsw %#x status %#x size %u off %u\n", slot,
				    mic_rd_ring[k].lsw, mic_rd_ring[k].status, size, off);
			}
			r2.bad++;                       /* (not given back: eight of them end the recording) */
			continue;
		}
		c2_clean(buf, R2_PERIOD);               /* the DSP wrote it: drop stale lines */
		for (uint32_t f = 0; f < size / 2; f++) {
			int32_t v = pcm[f], s[2];

			r2.full += v >= 32760 || v <= -32760;
			s[0] = s[1] = v * MIC_GAIN;
			lim_frame(mic_lim, MIC_LIMIT, s);
			v = (s[0] + 2048) >> 12;
			r2.peak = GREATER(r2.peak, (uint32_t)(v < 0 ? -v : v));
			r2.sumsq += (uint64_t)((int64_t)v * v);
			msv_ring[(at + f) % MSV_RING_FRAMES] = (int16_t)v;
		}
		__atomic_store_n(&msv_written, at + size / 2, __ATOMIC_RELEASE);
		r2.frames += size / 2;
		mic_last_us = now_us();
		r2_read(w, slot, r2.handle);            /* event_handler: q6apm_read while running */
		if (!g_tx_data(apps, w, sizeof(w)) && mic_why == NULL) {
			mic_why = "a buffer could not be given back to the DSP";
		}
	}
}

/*
 * the loop's thread is busy elsewhere (the amplifiers' power-up takes 170 ms, a graph of DisplayPort's as long): the ring has 80
 * to 160 ms, so the buffers are looked after from there. Nothing when no recording runs.
 */
static void
mic_meanwhile(bool pump)
{
	if (mic_run && !mic_left) {
		if (pump) {
			g_pump();
		}
		mic_take(mic_apps);
	}
}

/* a fault in bank 7 while a recording's path is there and outside the speakers' window: the recording's; it is cleared */
static bool
mic_fault(uint32_t fsr)
{
	const uint32_t far = rd(c2.cb + 0x60);

	if (!mic_seen || (far >= (uint32_t)C2_IOVA && far < (uint32_t)C2_IOVA + C2_BUF_SIZE)) {
		return false;
	}
	if (mic_why == NULL) {
		mic_why = "an SMMU fault";
		micsay("bank %u FSR %#x (FAR %#x_%08x, FSYNR0 %#x): not in the speakers' window: the recording ends, they go on\n",
		    c2.bank, fsr, rd(c2.cb + 0x64), far, rd(c2.cb + 0x68));
	}
	wr(c2.cb + 0x58, fsr);
	settle();
	return true;
}

/* one recording: up, as long as macOS records, down */
static void
mic_main(__unused void *arg, __unused wait_result_t result)
{
	struct mic_path p;
	const uint64_t t0 = now_us();
	uint64_t t1, off = 0;
	const char *why;
	bool hpf = false, clean, worked;

	mic_thread = current_thread();
	bzero(&p, sizeof(p));
	mic_writes = mic_bad = mic_cdc_writes = mic_cdc_bad = mic_told = 0;
	why = mic_dead() ? "the DSP has crashed" : mic_bus_up(&p);
	if (why == NULL) {
		why = mic_path_up(&p);
	}
	t1 = now_us();
	if (why == NULL) {
		ice_mic_live = 1;
		mic_opens++;
		if (mic_opens <= MIC_LINES) {
			micsay("ON in %llu ms: macOS records from the bottom microphone (AMIC1, ADC1 +21 dB, TX DEC0, "
			    "TX_CODEC_DMA_TX_3; +14 dB under a limiter at -1 dBFS); the speakers go on\n", (t1 - t0) / 1000);
		}
		while (why == NULL && !mic_stop) {
			const uint64_t now = now_us();

			if (mic_want != 0) {
				off = 0;
			} else if (off == 0) {
				off = now;
			} else if (now - off > MIC_KEEP_US) {
				break;
			}
			if (!hpf && now - p.on_us >= 300000ull) {       /* tx_macro_tx_hpf_corner_freq_callback */
				hpf = true;
				(void)mic_dec_hpf_work(&p.txm);
				mic_r1c_status(&p.swr, &p.txm, p.dev, "300 ms on");
			}
			mic_level_apply(&p.txm, &p.level);      /* INST17R8 N-13: the Mic device's input level, if it moved */
			sleep_ms(10);
			why = mic_why;
			if (why == NULL && now_us() - mic_last_us > 3000000ull) {
				why = "the DSP filled no buffer for 3 s";
			}
			if (mic_dead()) {
				why = "the DSP has crashed";
			}
		}
	}
	ice_mic_live = 0;
	__atomic_store_n(&msv_live, 0, __ATOMIC_RELEASE);
	worked = why == NULL || r2.frames != 0;
	clean = mic_path_down(&p);
	bzero(msv_ring, MSV_RING_FRAMES * sizeof(int16_t));     /* nothing of the recording kept in memory */
	mic_rms = mic_dbfs(r2.frames != 0 ? mic_isqrt(r2.sumsq / r2.frames) : 0);
	if (mic_dead() && !mic_left) {
		why = "the DSP has crashed";            /* (not what came of it: an answer that is missing) */
	} else if (why == NULL && !clean) {
		why = "it did not go back down as wanted";
	}
	if (why != NULL) {
		/* three in a row that gave no sound end the tries, and so does a crash of the DSP; one that worked is none of them */
		mic_fails = mic_dead() ? 3 : worked ? 0 : mic_fails + 1;
		mic_failed++;
		micsay("FAILED after %llu ms: %s; %llu frames given (%u bad buffers); %u register writes, %u not as wanted; %s; %s\n",
		    (now_us() - t0) / 1000, why, r2.frames, r2.bad, mic_writes + mic_cdc_writes, mic_bad + mic_cdc_bad, clean ?
		    "everything put back" : "NOT ALL PUT BACK", mic_fails < 3 ? "the next recording tries again" :
		    "\"Mic\" gives silence until the next start of the system");
	} else {
		mic_fails = 0;
		if (mic_opens <= MIC_LINES) {
			micsay("OFF after %llu ms: %llu frames, peak %d dBFS, RMS %d dBFS, limiter down to %d dB, %u samples at "
			    "full scale in front of it, %u buffers not as expected; everything put back%s\n", (now_us() - t1) / 1000,
			    r2.frames, mic_dbfs(r2.peak), mic_rms, mic_dbfs(mic_lim->least >> 15), r2.full, r2.bad,
			    mic_opens == MIC_LINES ? " (no more of these lines in this boot)" : "");
		}
	}
	mic_thread = NULL;
	__atomic_store_n(&mic_run, false, __ATOMIC_RELEASE);    /* (the last thing: the loop may begin the next one now) */
}

static bool
mic_may(uint32_t want)
{
	return mic_od && want != 0 && want != mic_tried && mic_fails < 3;
}

/* the sound service's loop, each pass */
static void
mic_pass(struct gchan *apps, bool begin)
{
	const uint32_t want = __atomic_load_n(&mic_want, __ATOMIC_ACQUIRE);
	const bool runs = __atomic_load_n(&mic_run, __ATOMIC_ACQUIRE);
	const uint64_t now = now_us();
	thread_t thread;

	if (mic_left) {
		return;                         /* (its thread may still be there: nothing of its is touched any more) */
	}
	if (runs) {
		mic_box_serve(apps);
		mic_take(apps);
	}
	if (runs ? now >= mic_look_us : mic_seen) {     /* the bank: every 20 ms, and once more when the path has gone */
		const uint32_t fsr = rd(c2.cb + 0x58);

		mic_look_us = now + 20000;
		if (fsr != 0 && fsr != c2_fsr_found) {
			(void)mic_fault(fsr);
		}
		mic_seen = runs;
	}
	if (!runs && begin && mic_may(want)) {
		mic_tried = want;
		mic_apps = apps;
		if (msv_ring == NULL) {                 /* once: they stay for the next recordings */
			msv_ring = (int16_t *)kalloc_data(MSV_RING_FRAMES * sizeof(int16_t), Z_WAITOK | Z_ZERO);
		}
		if (mic_lim == NULL) {
			mic_lim = (struct snd_limiter *)kalloc_data(sizeof(*mic_lim), Z_WAITOK | Z_ZERO);
		}
		if (msv_ring == NULL || mic_lim == NULL) {
			micsay("no memory: \"Mic\" gives silence\n");
			return;
		}
		lim_reset(mic_lim);
		bzero(&r2, sizeof(r2));
		mic_box.state = BOX_FREE;
		mic_box.lost = 0;
		mic_rd_out = mic_rd_in;
		msv_from = msv_written;
		mic_why = NULL;
		mic_stop = false;
		mic_seen = mic_run = true;
		if (kernel_thread_start(mic_main, NULL, &thread) != KERN_SUCCESS) {
			mic_seen = mic_run = false;
			micsay("no thread: \"Mic\" gives silence\n");
			return;
		}
		thread_deallocate(thread);
	}
}

/* true: the loop must not sleep on the doorbell */
static bool
mic_busy(void)
{
	return !mic_left && (mic_run || mic_may(mic_want));
}

/* the sound service starts: the word, and once a boot where "Mic" gets its samples from */
static void
mic_ready(void)
{
	static bool told;

	mic_od = mic_od_on();
	if (mic_od && !told) {
		told = true;
		redwood_audio_set_source("the bottom microphone (icemic_od=1: opened while macOS records, beside the speakers)",
		    msv_take);
	}
}

/* the sound service ends: a recording is put back while this loop still carries its packets, in 4 s at the most */
static void
mic_end(struct gchan *apps)
{
	const uint64_t t0 = now_us();

	mic_stop = true;
	while (mic_run && now_us() - t0 < 4000000ull) {
		g_pump();
		mic_pass(apps, false);
		sleep_ms(1);
	}
	mic_pass(apps, false);          /* (its last look at the bank) */
	if (mic_run) {
		mic_left = true;
		micsay("a recording's path was not back down after 4 s: left to itself, no other before the next start of the "
		    "system\n");
	}
	mic_tried = 0;                  /* a program that still records gets the microphone again if the service comes back */
}

/*
 * ---- P123-T6: the DSP rests while nothing plays: icesnd_rest=S (built in 0: never, as before) --------------------------------
 * The stream's graph and the back end's run on the DSP from the service's start on, day and night, also while nothing plays. With
 * the word both are stopped S seconds after the last sound's amplifiers went down (nothing in the ring, no recording, no monitor),
 * the stream's first; the next sound starts them again, the back end's first, by the very commands of the service's start but
 * GRAPH_OPEN: they stay open and the buffer stays mapped. That is 15 commands of about 1.3 ms, and the sound waits in the ring.
 * Method: UniXNU-iceland ed9dc17c91, IcelandAudioProbe.cpp startOutput / stopOutput (BSD-2-Clause-Patent); the formats are sent
 * again as Linux does for each stream (q6apm-dai.c prepare; facts only).
 * The bit clock's vote (PRI_TDM_IBIT) is never given back for a rest: a DSP with no graph and no such vote goes into its LLCC
 * island, which nobody sets up on this kernel, and crashes (run cwifi9: "Island SCID 12 is not configured" 0.14 s after the
 * release). With the vote held it lived on in every run that ended its sound service (7 to 15 s were seen).
 * A DSP that does not stop or start them as asked: the service starts anew, and there is no more rest in this boot.
 */
static bool snd_resting;                /* both graphs are stopped */
static bool snd_norest;

static bool
snd_graphs(struct gchan *apps, bool run)
{
	const bool ok = run ? au_be_start(apps) && tone_fe_start(apps) : tone_fe_stop(apps) && au_be_stop(apps);

	snd_resting = ok && !run;
	snd_norest |= !ok;
	return ok;
}

/* what the DSP still holds is played out or given back, 0.3 s at the most */
static void
snd_drain(uint32_t sent, uint32_t *done)
{
	for (int i = 0; i < 300 && *done != sent; i++) {
		g_pump();
		for (; tone_done_out != tone_done_in; tone_done_out++) {
			(*done)++;
		}
		sleep_ms(1);
	}
}

/* P123-60: the loop stands still for the system's sleep, from hakios_iceland_snd_down to _up; false: the DSP does not do as asked */
static bool
snd_parked(struct gchan *apps, bool *amps, uint32_t sent, uint32_t *done)
{
	const uint64_t t0 = now_us();
	uint32_t asked = PARK_ASKED;

	dpt_step(apps, true);           /* a monitor's stream; it opens again if macOS plays to it after the sleep */
	if (*amps) {
		*amps = false;
		(void)snd_amps(false);
	}
	mic_end(apps);                  /* a recording; it begins again if macOS still records then */
	snd_drain(sent, done);
	if (!snd_resting && !snd_graphs(apps, false)) {
		return false;
	}
	snd_drain(sent, done);          /* (a stop gives back what was not played) */
	tone_done_out = tone_done_in;
	*done = sent;
	if (__atomic_compare_exchange_n(&snd_park, &asked, PARKED, false, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
		say("snd: down for the system's sleep after %llu ms\n", (now_us() - t0) / 1000);
		while (__atomic_load_n(&snd_park, __ATOMIC_ACQUIRE) == PARKED && !g_broken && !adsp_stop_req) {
			g_pump();
			if (svc_shared()) {
				svc_shared_poll(NULL);
			}
			hakios_iceland_ipcc_dsp_wait(2, true, dsp_glink_waiting);
		}
		say("snd: up again after the sleep\n");
	}
	lck_mtx_lock(&snd_lock);
	snd_tail = snd_head;            /* what waited is of before the sleep */
	lck_mtx_unlock(&snd_lock);
	return true;
}

/* the service loop (the stream graph runs; the amplifiers are down): false on a failure */
static bool
snd_service(struct gchan *apps)
{
	uint64_t t0 = now_us(), last_loud = 0, fed = 0, selftest_k = 0;
	uint64_t last_io = 0, fed_silence = 0, dropped = 0, done_at = t0;
	uint64_t last_guard = 0, look_most = 0, idle_at = t0, back_most = 0;
	uint32_t rest_s = 0, rests = 0;
	uint32_t clips = 0, guard_polls = 0;
	uint32_t sent = 0, done = 0, bad = 0, peak_in = 0, peak_out = 0, pieces_loud = 0, ups = 0;
	uint64_t padded = 0;
	bool amps = false, ok = true, muted = false, mid_done = false;
	bool io = false;
	uint64_t amps_at = 0;
	const char *why = NULL;
	char life[112];
	int life_n;
	uint32_t spk_slots = TONE_SLOTS, spk_ahead = TONE_AHEAD, dpa_w = 0, tone_w = 1, tone_got = 0;
	struct snd_tone *tone = NULL;           /* P123-97: the curve's state; NULL: the old path */
	uint64_t tone_us = 0;
	/*
	 * P123-97: dry: no sound is on its way to the DSP. rest: the audio server's IO runs, or has ended and not all of its sound
	 * is out: the ring's last frames, then a piece of zeros that pushes the curve's last 5.5 ms out, go at once.
	 */
	bool dry = true, rest = false;

	(void)PE_parse_boot_argn("icedpa", &dpa_w, sizeof(dpa_w));      /* DPA2: bit 0x20, the DP tone (absent: as before) */
	dpt_word = dpa_w & 0x60u;
	dpd_on = (dpa_w & 0x40u) != 0;                                  /* DPA3: bit 0x40, macOS's DisplayPort device */
	if (dpd_on) {
		int16_t *r = (int16_t *)kalloc_data(DPD_RING_FRAMES * 4, Z_WAITOK | Z_ZERO);

		lck_mtx_lock(&dpd_lock);
		dpd_ring = r;
		dpd_head = dpd_tail = dpd_lost = 0;
		lck_mtx_unlock(&dpd_lock);
		dpd_fail_start = ~0u;
		if (r == NULL) {
			dpd_on = false;
			dpt_word = 0;
			say("snd: icedpa 0x40 (DPA3): no memory for the DP ring: the DP device's path is OFF\n");
		}
	}
	if (dpt_word != 0) {
		spk_slots = DPT_SLOT0;
		spk_ahead = DPT_SLOT0;
		say("snd: icedpa %#x (%s): the DP %s path is armed: the speakers keep C2 slots 0-%u (%u ahead), the DP stream "
		    "slots %u-%u (%u ahead); %s\n", dpt_word, dpd_on ? "DPA3" : "DPA2", dpd_on ? "device's" : "tone", DPT_SLOT0 - 1,
		    spk_ahead, DPT_SLOT0, DPT_SLOT0 + DPT_SLOTS - 1, DPT_SLOTS, dpd_on ? "macOS's DisplayPort device fills a 2 s ring; "
		    "the DP graphs open while macOS plays to it and icedp's engine runs, close 3 s after its IO stops; no PRM message" :
		    "it starts when icedp's audio engine runs");
	}
	snd_ring = (int16_t *)kalloc_data(SND_RING_FRAMES * 4, Z_WAITOK | Z_ZERO);
	if (snd_ring == NULL) {
		say("snd: no memory for the ring\n");
		return false;
	}
	snd_head = snd_tail = snd_lost = 0;
	tone_done_in = tone_done_out = 0;
	(void)PE_parse_boot_argn("icesnd_tone", &tone_w, sizeof(tone_w));
	if (tone_w == 1 && (tone = (struct snd_tone *)kalloc_data(sizeof(*tone), Z_WAITOK | Z_ZERO)) != NULL) {
		tone_got = tone_sum(tone, (int16_t *)c2.buf);
		if (tone_got != TN_SUM) {
			kfree_data(tone, sizeof(*tone));
			tone = NULL;
		}
	}
	if (tone == NULL || !snd_vol_here) {
		ice_snd_tone = tone != NULL;    /* (a new start keeps what kern.icesnd_tone says) */
	}
	if (tone == NULL && snd_vol_here) {     /* (only if a new start lost its curve: a period the device left alone passes) */
		snd_vol_here = false;
		sleep_ms(10);
	}
	snd_vol_here = tone != NULL;
	redwood_audio_set_sink("the speakers (iceland: ADSP stream graph, icesnd)", snd_sink);
	mic_ready();                            /* P123-96 */
	ice_snd_live = 1;
	life_n = snd_secs == 0 ? snprintf(life, sizeof(life), "with no time limit (icesnd_secs=0)") :
	    snprintf(life, sizeof(life), "for %u s (icesnd_secs)", snd_secs);
	if (snd_end != 0) {
		snprintf(life + life_n, sizeof(life) - (size_t)life_n, ", until %u s at the latest (12 s before reset-after)", snd_end);
	}
	say("snd: SERVICE UP %s: /dev/redwood-audio -> ring -> WR_SH_MEM_EP; cap %u of 32767 (%s), selftest %u; "
	    "amplifiers come up with the first sound\n", life, snd_cap, snd_cap == (uint32_t)SND_CAP_DEFAULT ?
	    "-20.0 dBFS" : snd_cap < (uint32_t)SND_CAP_DEFAULT ? "below -20 dBFS" : snd_cap == (uint32_t)SND_CAP_STOCK ?
	    "LOUD: -8.0 dBFS, the stock level" : "LOUD TEST",
	    snd_selftest);
	if (tone != NULL) {
		say("snd: tone curve ON (icesnd_tone=1; kern.icesnd_tone): 9 filters, 2.5:1 over -24 dBFS, +9 dB, limiter at the cap, "
		    "then the volume; self-check %#x as on the PC\n", tone_got);
	} else {
		say("snd: tone curve OFF (%s): flat, as before; high-pass 150 Hz %s\n", tone_w != 1 ? "icesnd_tone=0" : tone_got == 0 ?
		    "no memory" : "ITS SELF-CHECK FAILED", snd_hp_on ? "on" : "OFF (icesnd_hp=0)");
	}
	say("snd: %u ms of quiet after the amplifiers come up; the self-test's tones climb 4 dB each, the last one at %s\n",
	    snd_preroll, tone != NULL ? "full scale (before the tone curve)" : "the cap");
	bzero(snd_hp_state, sizeof(snd_hp_state));
	snd_resting = false;
	(void)PE_parse_boot_argn("icesnd_rest", &rest_s, sizeof(rest_s));       /* P123-T6 */
	if (rest_s != 0 && snd_norest) {
		rest_s = 0;
		say("snd: the DSP's graphs do not rest any more in this boot\n");
	} else if (rest_s != 0) {
		rest_s = LESSER(rest_s, 3600u);
		say("snd: the DSP's graphs rest after %u s with nothing to play (icesnd_rest)\n", rest_s);
	}
	g_quiet = true;
	while (ok && !g_broken && !adsp_stop_req && !snd_over(t0)) {
		uint64_t now = now_us();
		uint32_t gen = 0, below = 0;

		/*
		 * the selftest: a writer of 1 s of 440 Hz at full scale, 5 s in, at real time. w4-audio: icesnd_selftest=N
		 * (at most 20) writes it N times, 20 s apart (5, 25, 45 ... s after the service's start), so whoever listens at
		 * the tablet need not catch one second; between two the amplifiers go down as after any sound (3 s of quiet).
		 */
		if (snd_selftest && now - t0 >= 5000000ull && (now - t0 - 5000000ull) / 20000000ull != selftest_k &&
		    (now - t0 - 5000000ull) / 20000000ull < LESSER(snd_selftest, 20u) && fed >= TONE_FRAMES) {
			selftest_k = (now - t0 - 5000000ull) / 20000000ull;
			fed = 0;
		}
		if (snd_selftest && now - t0 >= 5000000ull + selftest_k * 20000000ull && fed < TONE_FRAMES) {
			/*
			 * w4-audio (16 Nov): a ladder, not six equal tones: the last tone at full scale (it leaves at the cap),
			 * each one before it 4 dB lower, at most 20 dB down (Q15: 10^(-4k/20)). With the stock cap and six tones:
			 * -28, -24, -20, -16, -12, -8 dBFS. A microphone must hear 4 dB steps; smaller steps at the top are
			 * compression or clipping somewhere, and the third tone is the -20 dBFS of run w4-audio-d2-2l-r3.
			 */
			static const int32_t ladder_q15[6] = { 32768, 20675, 13045, 8231, 5193, 3277 };
			uint64_t due = (now - t0 - 5000000ull - selftest_k * 20000000ull) * TONE_RATE / 1000000ull;
			uint32_t last = LESSER(snd_selftest, 20u) - 1, down = last - (uint32_t)LESSER(selftest_k, (uint64_t)last);
			int32_t step = ladder_q15[LESSER(down, 5u)];
			int16_t f[2 * 256];
			uint32_t n = 0;

			if (fed == 0 && due != 0) {
				g_quiet = false;
				say("snd: self-test tone %llu of %u: %s, 1 s, %u dB under full scale (peak %u of 32767 %s)\n",
				    selftest_k + 1, last + 1, "440 / 600 Hz in turn, 125 ms each",
				    4 * LESSER(down, 5u), (uint32_t)(((uint64_t)(tone != NULL ? 32767u : snd_cap) * (uint32_t)step) >> 15),
				    tone != NULL ? "in front of the tone curve" : "after the cap");
				g_quiet = true;
			}
			/*
			 * Everything that is due goes into the ring now, 256 frames at a time. Until tablet run w4-audio-r4d it was
			 * 256 frames a pass at the most: after the amplifiers' start (this thread, 0.4 s) the writer crawled behind
			 * and the sender, below, sent what little there was with zeros behind it -- a quarter of a second of chopped
			 * tone at the head of each one, in the microphone's record 10 dB under the rest.
			 */
			while (fed < TONE_FRAMES && fed < due) {
				for (n = 0; fed < TONE_FRAMES && fed < due && n < 256; n++, fed++) {
					int32_t v = (int32_t)(((int64_t)snd_test_sample((uint32_t)fed) * step) >> 15);

					v = v > 32767 ? 32767 : v < -32767 ? -32767 : v;
					f[2 * n] = f[2 * n + 1] = (int16_t)v;
				}
				if (snd_sink(f, n) != n) {
					break;
				}
			}
		}
		{
			/*
			 * 21v: iOS's volume (REDWOOD_AUDIO_SET_VOLUME from the HAL plug-in: `below` eighths of a dB under full,
			 * muted) on top of the cap: vol_q15 = 32768 x 10^(-below / 160), computed when the setting changes
			 * (10^(-1/160) = 0.985711 = 32300 / 32768, one step per eighth of a dB; under -96 dB: silence). The cap
			 * still bounds every sample.
			 */
			bool set = redwood_audio_volume(&below, &muted, &gen);

			if (!set) {
				muted = false;
				below = 0;
			}
			if (gen != snd_vol_gen || !snd_vol_known) {
				uint64_t q = 32768;

				for (uint32_t k = 0; k < below && q != 0; k++) {
					q = (q * 32300 + 16384) >> 15;
					if (k >= 768) {
						q = 0;
					}
				}
				snd_vol_q15 = muted ? 0 : (uint32_t)q;
				snd_vol_gen = gen;
				snd_vol_known = true;
				g_quiet = false;
				say("snd: volume: iOS %s%u/8 dB under full%s -> gain %u/32768 on the cap %u (peak at most %u of 32767)\n",
				    set ? "" : "(not set yet) ", below, muted ? ", MUTED" : "", snd_vol_q15, snd_cap,
				    (uint32_t)(((uint64_t)snd_cap * snd_vol_q15) >> 15));
				g_quiet = true;
			}
		}
		g_pump();
		if (svc_shared()) {
			svc_shared_poll(NULL);  /* laneD: the share's clients (the sensors) ride this loop while it runs */
		}
		while (tone_done_out != tone_done_in) {
			if (tone_done_ring[tone_done_out % 64].status != 0) {
				bad++;
			}
			tone_done_out++;
			done++;
			done_at = now;
		}
		/* P123-95: a path that takes nothing any more (a piece is 21 ms) plays nothing: the service ends and starts anew */
		if (sent == done) {
			done_at = now;
		} else if (now - done_at > 2000000ull) {
			ok = false;
			why = "the DSP took no buffer for 2 s";
			break;
		}
		if (ice_snd_live == 0) {
			ok = false;
			why = "kern.icesnd_live=0 was written: a new start is asked";
			break;
		}
		if (__atomic_load_n(&snd_park, __ATOMIC_ACQUIRE) != PARK_NO) {          /* P123-60: the system is about to sleep */
			if (!snd_parked(apps, &amps, sent, &done)) {
				ok = false;
				why = "the DSP did not stop its graphs for the system's sleep";
				break;
			}
			if (tone != NULL) {
				tone_reset(tone);
			}
			dry = true;
			rest = false;
			continue;
		}
		dpt_step(apps, false);          /* DPA2 (icedpa 0x20): the DP tone's pass (nothing without the word) */
		mic_pass(apps, true);           /* P123-96: the microphone's packets and buffers; its start when macOS records */
		io = snd_io_running();
		if (io) {
			last_io = now;
			rest = tone != NULL;
		}
		if (snd_resting && (io || snd_head != snd_tail || rest_s == 0)) {       /* P123-T6 (0: after the system's sleep) */
			if (!snd_graphs(apps, true)) {
				ok = false;
				why = "the DSP did not start its graphs again";
				break;
			}
			back_most = GREATER(back_most, now_us() - now);
			say_if(false, "snd: the rest is over: the DSP's graphs run again after %llu ms\n", (now_us() - now) / 1000);
		}
		if (io && !amps) {
			/*
			 * w4-audio round 5b: the audio server has started IO, so the amplifiers come up now, before any sample,
			 * out of the way of the stream. Whatever silence waited in the ring while they started is dropped, so
			 * the stream is not late for the rest of this IO.
			 */
			uint64_t silent = 0;

			g_quiet = false;
			say_if(false, "snd: the audio server started IO at %llu ms: amplifiers up before the first sample\n", (now - t0) /
			    1000);
			amps = true;
			ups++;
			amps_at = now;
			mid_done = false;
			last_loud = now;
			if (!snd_amps(true)) {          /* CH2: icesnd_clkfirst's clock check first */
				ok = false;
				why = "the amplifiers did not all come up as wanted";
			} else {
				lck_mtx_lock(&snd_lock);
				while (snd_head - snd_tail > SND_PIECE_FRAMES) {
					uint32_t at = (uint32_t)(snd_tail % SND_RING_FRAMES);
					int32_t l = snd_ring[2 * at], r = snd_ring[2 * at + 1];

					if (l < -SND_SILENCE || l > SND_SILENCE || r < -SND_SILENCE || r > SND_SILENCE) {
						break;
					}
					snd_tail++;
					silent++;
				}
				lck_mtx_unlock(&snd_lock);
				dropped += silent;
				say_if(false, "snd: amplifiers up after %llu ms; %llu silent frames that waited were dropped\n",
				    (now_us() - now) / 1000, silent);
				last_guard = now_us();
			}
			g_quiet = true;
		}
		/*
		 * round 5c: the guard, four times a second while the amplifiers are up. A fresh now_us(): in a pass in which
		 * they have just come up, last_guard was taken after `now`, and the difference would wrap round.
		 */
		if (ok && amps && now_us() - last_guard >= 250000ull) {
			const uint64_t look = now_us();
			const bool well = amp_guard_poll(&clips);

			last_guard = now;
			look_most = GREATER(look_most, now_us() - look);
			if (guard_polls++ == 0) {               /* P123-T3 */
				say("amp: guard: a look at the six takes %llu us, the bus at %u kHz (iceamp_khz)\n", now_us() - look, amp_khz);
			}
			if (!well) {
				g_quiet = false;
				amp_guard_silence();
				say("snd: GUARD: an amplifier alarm at %llu ms: silenced, powering down, the service stops\n",
				    (now - t0) / 1000);
				g_quiet = true;
				ok = false;
				snd_how = SND_ALARM;            /* P123-95: no new start after this one */
				why = "GUARD: an amplifier alarm";
			}
		}
		if (tone != NULL) {                     /* P123-97: (a guard poll has just taken its time: what the DSP holds now) */
			g_pump();
			for (; tone_done_out != tone_done_in; tone_done_out++, done++) {
				bad += tone_done_ring[tone_done_out % 64].status != 0;
				done_at = now;
			}
		}
		while (ok && sent - done < spk_ahead) {
			uint64_t avail;
			uint32_t take, slot = sent % spk_slots, fsr, loudest = 0;      /* DPA2: 0..9 with the DP tone's word */
			int16_t *pcm = (int16_t *)(c2.buf + (vm_offset_t)slot * TONE_PIECE);

			lck_mtx_lock(&snd_lock);
			avail = snd_head - snd_tail;
			lck_mtx_unlock(&snd_lock);
			/* a whole piece, or what is left once the writer has paused 30 ms (the rest is zeros) */
			/*
			 * (w4-audio-r4d: the pause is measured from the clock now. `now` is this pass's start, and a write later
			 * in the same pass -- the self-test's, or a writer on another core -- made the difference wrap, so every
			 * short rest went out at once with zeros behind it: 343 pieces for six seconds of tone, not 282.)
			 */
			/*
			 * w4-audio round 5b: a piece of zeros whenever the amplifiers are up and the ring is empty and the DSP
			 * holds fewer than two pieces. The stream never starves while the amplifiers are up (Linux keeps the
			 * clock and the path running the same way), and at most two pieces (43 ms) stand before the next real
			 * frame.
			 */
			if (avail == 0 && !(amps && (sent - done < 2 || (rest && !io)))) {
				break;
			}
			if (avail < SND_PIECE_FRAMES && (io || !rest)) {
				uint64_t wrote = snd_last_write_us(), clock = now_us();

				if (clock < wrote || clock - wrote < 30000ull) {
					break;
				}
			}
			fsr = rd(c2.cb + 0x58);
			if (fsr != 0 && fsr != c2_fsr_found && !mic_fault(fsr)) {
				say("snd: bank %u FSR %#x (FAR %#x_%08x): a DSP access faulted -- the service stops\n", c2.bank, fsr,
				    rd(c2.cb + 0x64), rd(c2.cb + 0x60));
				ok = false;
				why = "an SMMU fault on bank 7";
				break;
			}
			take = (uint32_t)LESSER(avail, (uint64_t)SND_PIECE_FRAMES);
			/*
			 * P123-97: a cushion. A stretch of sound (the ring was empty, or the DSP has run out) begins with at least three
			 * pieces, 64 ms, at the DSP and in the ring, zeros in front if that is what it takes (the piece that plays is
			 * not counted: it may be nearly over). A poll of the six amplifiers holds this thread four times a second, at
			 * iceamp_khz=100 for 26 ms, longer than a piece lasts: with one piece ahead each sound began with a row of
			 * short gaps.
			 */
			if (tone != NULL) {
				rest &= io || take != 0;
				dry |= take == 0 || sent == done;
				if (dry && take != 0) {
					if ((uint64_t)(sent - done) * SND_PIECE_FRAMES + avail < (sent == done ? 3 : 4) * SND_PIECE_FRAMES) {
						take = 0;
					} else {
						dry = false;
					}
				}
			}
			if (take == 0) {
				fed_silence++;          /* a piece of zeros, not padding behind a short piece */
			} else {
				padded += SND_PIECE_FRAMES - take;
			}
			lck_mtx_lock(&snd_lock);
			for (uint32_t i = 0; i < SND_PIECE_FRAMES; i++) {
				for (uint32_t c = 0; c < 2; c++) {
					int32_t in = 0, out;
					uint32_t m;

					if (i < take) {
						in = snd_ring[2 * ((snd_tail + i) % SND_RING_FRAMES) + c];
					}
					m = (uint32_t)(in < 0 ? -in : in);
					peak_in = GREATER(peak_in, m);
					loudest = GREATER(loudest, m);
					if (tone != NULL) {
						pcm[2 * i + c] = (int16_t)in;   /* P123-97: the curve below, not under the lock */
						continue;
					}
					if (snd_hp_on) {
						in = snd_hp(c, in);     /* (it may overshoot full scale: the clamp below holds the cap) */
					}
					out = muted ? 0 : (int32_t)(((int64_t)in * snd_cap + (in >= 0 ? 16383 : -16383)) / 32767);
					out = (int32_t)(((int64_t)out * snd_vol_q15) >> 15);
					out = out > (int32_t)snd_cap ? (int32_t)snd_cap : out < -(int32_t)snd_cap ? -(int32_t)snd_cap : out;
					peak_out = GREATER(peak_out, (uint32_t)(out < 0 ? -out : out));
					pcm[2 * i + c] = (int16_t)out;
				}
			}
			snd_tail += take;
			lck_mtx_unlock(&snd_lock);
			if (tone != NULL) {
				uint64_t t1 = now_us();

				tone_run(tone, pcm, SND_PIECE_FRAMES, snd_cap, (uint32_t)(((uint64_t)snd_dev_vol * snd_vol_q15) >> 15),
				    ice_snd_tone != 0);
				tone_us += now_us() - t1;
				for (uint32_t i = 0; i < 2 * SND_PIECE_FRAMES; i++) {
					peak_out = GREATER(peak_out, (uint32_t)(pcm[i] < 0 ? -pcm[i] : pcm[i]));
				}
			}
			if (peak_out > snd_cap) {
				ok = false;
				why = "GUARD: a sample above the cap";
				break;
			}
			if (loudest > SND_SILENCE && !muted) {
				last_loud = now;
				pieces_loud++;
				if (!amps) {
					g_quiet = false;
					say_if(false, "snd: sound at %llu ms: amplifiers up\n", (now - t0) / 1000);
					amps = true;
					ups++;
					amps_at = now;
					mid_done = false;
					if (!snd_amps(true)) {  /* CH2: icesnd_clkfirst */
						ok = false;
						why = "the amplifiers did not all come up as wanted";
						break;
					}
					/*
					 * w4-audio (16 Nov): the amplifiers are up and unmuted (140 ms on the tablet) BEFORE this first
					 * piece with sound is sent -- and now stay so for icesnd_preroll ms (300) more before it goes out,
					 * their start settled. Nothing is dropped: the piece and the ring wait (the ring holds 2 s).
					 */
					for (uint64_t until = now_us() + (uint64_t)snd_preroll * 1000ull; now_us() < until;) {
						g_pump();
						mic_meanwhile(false);
						sleep_ms(1);
					}
					say_if(false, "snd: amplifiers up after %llu ms, %u ms of it quiet: the sound goes out\n",
					    (now_us() - now) / 1000, snd_preroll);
					last_guard = now_us();
					g_quiet = true;
				}
			}
			c2_clean(c2.buf + (vm_offset_t)slot * TONE_PIECE, TONE_PIECE);
			if (!tone_send(apps, slot, TONE_PIECE)) {
				ok = false;
				why = "a buffer could not be sent";
				break;
			}
			sent++;
		}
		if (amp_stat >= 2 && amps && !mid_done && now - amps_at >= 2000000ull) {   /* 17w: one look while it plays */
			mid_done = true;
			g_quiet = false;
			amp_status_all("2 s into the sound");
			g_quiet = true;
		}
		if (amps && !io && now - GREATER(last_loud, last_io) > SND_QUIET_MS * 1000ull) {
			g_quiet = false;
			say_if(false, "snd: %u ms without sound or IO at %llu ms: amplifiers down\n", SND_QUIET_MS, (now - t0) / 1000);
			amps = false;
			(void)snd_amps(false);          /* CH2: icesnd_clkfirst */
			g_quiet = true;
		}
		/*
		 * DSP1 (icedsp_irq=1): with the amplifiers down, no IO, nothing in the ring or at the DSP and no self-test, the pass
		 * waits for a doorbell, a write into the ring (snd_sink kicks) or the safety timeout; while sound is about, 1 ms as
		 * before
		 */
		const bool idle = !amps && !io && snd_selftest == 0 && sent == done && snd_head == snd_tail && !dpt_busy() && !mic_busy();

		if (!idle || snd_resting) {
			idle_at = now;
		} else if (rest_s != 0 && now - idle_at >= rest_s * 1000000ull) {       /* P123-T6 */
			if (!snd_graphs(apps, false)) {
				ok = false;
				why = "the DSP did not stop its graphs for a rest";
				break;
			}
			rests++;
			say_if(false, "snd: %u s with nothing to play: the DSP's graphs rest\n", rest_s);
		}
		hakios_iceland_ipcc_dsp_wait(1, idle, dsp_glink_waiting);
	}
	g_quiet = false;
	dpt_step(apps, true);                   /* DPA2: the DP graphs closed with the service (never left to the DSP's stop) */
	if (dpd_on) {                           /* DPA3: the DP device's ring gone (its sink takes nothing from now on) */
		int16_t *r;

		lck_mtx_lock(&dpd_lock);
		r = dpd_ring;
		dpd_ring = NULL;
		lck_mtx_unlock(&dpd_lock);
		if (r != NULL) {
			kfree_data(r, DPD_RING_FRAMES * 4);
		}
		say("DP dev: the sound service ends: %u open(s) of the DP stream in all, %llu frames lost at the ring\n", dpd_opens,
		    dpd_lost);
	}
	redwood_audio_set_sink("nothing (iceland icesnd ended)", NULL);
	ice_snd_live = 0;
	if (amps) {
		(void)snd_amps(false);                  /* CH2: icesnd_clkfirst */
	}
	mic_end(apps);                          /* P123-96: a recording's path is put back before the bank and GLINK go */
	snd_drain(sent, &done);
	lck_mtx_lock(&snd_lock);
	kfree_data(snd_ring, SND_RING_FRAMES * 4);
	snd_ring = NULL;
	lck_mtx_unlock(&snd_lock);
	say("snd: SERVICE %s after %llu s: %u pieces sent (%u with sound), %u done (%u status not 0), %llu frames lost (ring "
	    "full), %llu frames of zeros behind short pieces, %llu pieces of silence fed, %llu silent frames dropped at IO "
	    "starts, %u guard polls (%u with clipping), peak in %u -> out %u of 32767 (cap %u), amplifiers up %u time(s), "
	    "now DOWN; bank 7 FSR %#x\n",
	    ok ? "ENDED" : "FAILED", (now_us() - t0) / 1000000, sent, pieces_loud, done, bad, snd_lost, padded, fed_silence,
	    dropped, guard_polls, clips, peak_in, peak_out, snd_cap, ups, rd(c2.cb + 0x58));
	if (guard_polls != 0 || rests != 0) {
		say("snd: the longest look at the amplifiers %llu us (%u kHz); the DSP's graphs rested %u time(s), up again within %llu ms\n",
		    look_most, amp_khz, rests, back_most / 1000);
	}
	if (tone != NULL) {
		say("snd: tone curve: compressor down to %d dB, limiter down to %d dB, %llu us a piece (of 21333)\n",
		    mic_dbfs((uint32_t)(((uint64_t)tone->comp_least << 15) / tn_gain[0])), mic_dbfs(tone->lim.least >> 15),
		    sent != 0 ? tone_us / sent : 0);
		kfree_data(tone, sizeof(*tone));
	}
	if (!ok) {
		say("snd: FAIL: %s\n", why);
	} else {
		snd_how = SND_ASKED;
	}
	return ok;
}

/* with the back end running silence: the stream graph, the amplifiers up, the tone, the amplifiers down, the graph */
static bool
tone_play(struct gchan *apps, vm_offset_t tlmm, uint32_t mode)
{
	const uint32_t pieces = (TONE_BYTES + TONE_PIECE - 1) / TONE_PIECE;
	uint32_t sent = 0, done = 0, bad = 0, first_bad_lsw = 0, first_bad_status = 0, peak = 0, ms = 0;
	uint64_t t_first = 0, t_last = 0, t_progress;
	bool ok, amps_up = false, played;
	const char *why = NULL;

	if (snd_clk_late) {                     /* CH2 item 3, icesnd_clkfirst=1: level B now, the back end's clock running */
		snd_clk_late = false;
		say("snd: icesnd_clkfirst=1: level B after the TDM clock (%s)\n", au_clock_runs() ? "running" : "NOT running");
		if (!tone_amps_prepare()) {
			say("tone: FAIL: %s\n", "the six amplifiers are not all ready");
			return false;
		}
	}
	ok = mode == 2 ? tone_fe_opened : tone_fe_open(apps, true);
	if (!ok) {
		why = "the stream graph did not open";
	}
	if (ok && !tone_fe_start(apps)) {
		ok = false;
		why = "the stream graph was not configured / started";
	}
	if (ok && snd_wanted == 1) {
		bool served;

		au_sample(tlmm, "stream graph started (service)");
		served = snd_service(apps);
		tone_fe_close(apps);
		return served;
	}
	if (ok) {
		say("tone: the stream graph runs, no data yet (the back end still sends zeros); amplifiers up next\n");
		au_sample(tlmm, "stream graph started");
		amps_up = true;
		if (!snd_amps(true)) {                  /* CH2: icesnd_clkfirst */
			ok = false;
			why = "the amplifiers did not all come up as wanted";
		}
	}
	if (ok && tone_stage == 2) {
		/* stage 2: no sample; the amplifiers stay up 1 s with the TDM running, the GPR pumped */
		say("tone: STAGE 2: amplifiers up, the stream graph running, NO sample sent; holding 1 s\n");
		for (int i = 0; i < 1000 && !g_broken; i++) {
			g_pump();
			sleep_ms(1);
		}
		c2_fault_report("stage 2 after 1 s");
		say("tone: STAGE 2 held 1 s: amplifiers down next\n");
		ok = false;
		why = "STAGE 2 (icetone_stage=2): no sample by design";
	}
	if (ok) {
		say("tone: amplifiers UP AND UNMUTED; the tone's %u pieces of %u bytes go out now\n", pieces, TONE_PIECE);
		tone_done_in = tone_done_out = 0;
		g_quiet = true;
		t_progress = now_us();
		while (done < pieces && ok && !g_broken) {
			while (ok && sent < pieces && sent - done < TONE_AHEAD) {
				uint32_t slot = sent % TONE_SLOTS, first = sent * (TONE_PIECE / 4),
				    frames = LESSER(TONE_PIECE / 4, TONE_FRAMES - first), len = frames * 4;
				int16_t *pcm = (int16_t *)(c2.buf + (vm_offset_t)slot * TONE_PIECE);
				uint32_t fsr = rd(c2.cb + 0x58);

				if (fsr != 0 && fsr != c2_fsr_found) {
					say("tone: bank %u FSR %#x before piece %u (FAR %#x_%08x FSYNR0 %#x): a DSP access faulted -- NO "
					    "further piece\n", c2.bank, fsr, sent, rd(c2.cb + 0x64), rd(c2.cb + 0x60), rd(c2.cb + 0x68));
					ok = false;
					why = "an SMMU fault on bank 7 while streaming";
					break;
				}
				for (uint32_t f = 0; f < frames; f++) {
					int32_t v = tone_sample(first + f);
					uint32_t m = (uint32_t)(v < 0 ? -v : v);

					peak = GREATER(peak, m);
					pcm[2 * f] = (int16_t)v;
					pcm[2 * f + 1] = (int16_t)v;
				}
				if (peak > (uint32_t)TONE_AMP_MAX) {
					ok = false;
					why = "GUARD: a sample above -40 dBFS (nothing of that piece sent)";
					break;
				}
				c2_clean(c2.buf + (vm_offset_t)slot * TONE_PIECE, len);
				if (!tone_send(apps, slot, len)) {
					ok = false;
					why = "a buffer could not be sent";
					break;
				}
				if (sent == 0) {
					t_first = now_us();
				}
				sent++;
			}
			g_pump();
			while (tone_done_out != tone_done_in) {
				uint32_t lsw = tone_done_ring[tone_done_out % 64].lsw, st = tone_done_ring[tone_done_out % 64].status;

				if (lsw != (uint32_t)(C2_IOVA + (done % TONE_SLOTS) * TONE_PIECE) || st != 0) {
					if (bad++ == 0) {
						first_bad_lsw = lsw;
						first_bad_status = st;
					}
				}
				tone_done_out++;
				done++;
				t_progress = now_us();
			}
			if (ok && now_us() - t_progress > 1000000ull) {
				ok = false;
				why = "the DSP took no buffer for 1 s";
			}
			sleep_ms(1);
		}
		t_last = now_us();
		g_quiet = false;
		ms = t_first ? (uint32_t)((t_last - t_first) / 1000) : 0;
		say("tone: %u of %u pieces sent, %u done by the DSP (%u not as expected%s), peak sample %u of 32767, %u ms "
		    "from the first send to the last done\n", sent, pieces, done, bad, bad ? "" : ": every status 0", peak, ms);
		if (bad) {
			say("tone: the first unexpected done: address %#x status %#x\n", first_bad_lsw, first_bad_status);
		}
		if (done == pieces && ms < 800) {
			say("tone: NOTE: taken faster than real time (%u ms for 1 s): the DSP may not have played all of it\n", ms);
		}
		for (int i = 0; i < 60; i++) {          /* the last piece's samples through the DSP's pipeline */
			g_pump();
			sleep_ms(1);
		}
	}
	if (amps_up) {
		bool down = snd_amps(false);            /* CH2: icesnd_clkfirst */

		say("tone: amplifiers %s\n", down ? "MUTED AND POWERED DOWN" : "NOT ALL CONFIRMED MUTED AND POWERED DOWN (above)");
	}
	played = ok && done == pieces && bad == 0;
	if (played) {
		say("tone: THE TONE PLAYED (1 s, 440 Hz, %s dBFS): %u buffers, %u bytes taken by the DSP in %u ms, peak %u of "
		    "32767, stream volume 8192 (0 dB)\n", tone_amp == TONE_AMP_MAX ? "-40" : "below -40", pieces, TONE_BYTES, ms,
		    peak);
	} else {
		say("tone: FAIL: %s\n", why ? why : "not every buffer was taken back as expected");
	}
	tone_fe_close(apps);
	return played;
}

/* level D on its own boot-arg: guards, amplifiers ready, C2 set up, C1 + the tone, C2 put back */
static bool
audio_tone(struct gchan *apps, uint32_t mode, uint32_t audio, uint32_t smmu)
{
	bool c1 = false, played = false;
	uint32_t amp = TONE_AMP_MAX;

	snd_how = SND_FAILED;                   /* P123-95: until the service itself says otherwise (snd_service) */
	mark(M_AUDIO, MARK_BUSY);
	say("tone: level D (icetone=%u, %s order): the stream at 0 dB, the amplifiers at the board's gain\n", mode, mode == 2 ?
	    "Linux's" : "the handover's");
	if ((mode != 1 && mode != 2) || audio != 1 || smmu != 1) {
		say("tone: REFUSED: icetone=1 (or 2) runs only with iceaudio=1 and icesmmu=1 (C2, the owner's yes) in the same "
		    "run: nothing touched\n");
		mark(M_AUDIO, MARK_FAIL);
		return false;
	}
	if (amp == 0 || amp > (uint32_t)TONE_AMP_MAX || TONE_VOL > TONE_VOL_MAX) {
		say("tone: REFUSED (GUARD): amplitude %u is above -40 dBFS (at most %d of 32767) or zero, or the volume %u above "
		    "%u: nothing touched\n", amp, TONE_AMP_MAX, TONE_VOL, TONE_VOL_MAX);
		mark(M_AUDIO, MARK_FAIL);
		return false;
	}
	tone_amp = (int32_t)amp;
	snd_args();
	if (snd_wanted == 1) {
		say("snd: icesnd=1: level D's path becomes the sound service (stage 3 forced; no tone of its own)\n");
		tone_stage = 3;
	}
	say("tone: STAGE %u of 3 (icetone_stage): %s\n", tone_stage, tone_stage == 1 ? "the amplifiers only, up 200 ms and "
	    "down: no SMMU, no stream graph, no back end, no TDM" : tone_stage == 2 ? "+ C2, the back end and the stream graph "
	    "with no sample, the amplifiers up 1 s" : "+ the samples (the whole tone)");
	snd_clk_late = snd_clkfirst != 0 && tone_stage >= 2;   /* CH2 item 3: level B in tone_play, after C1's clock */
	if (!snd_clk_late && !tone_amps_prepare()) {
		say("tone: REFUSED: the six amplifiers are not all ready (powered down and muted as found): no SMMU write, no "
		    "graph\n");
		mark(M_AUDIO, MARK_FAIL);
		return false;
	}
	if (tone_stage == 1) {
		bool up, down;

		say("tone: STAGE 1: amplifiers up (no TDM clock: their manager waits)\n");
		up = tone_amps_power(true);
		sleep_ms(200);
		say("tone: STAGE 1: amplifiers down\n");
		down = tone_amps_power(false);
		say("tone: STAGE 1 %s: up %s, down %s (no SMMU write, no graph, no back end)\n", up && down ? "PASS" : "FAIL",
		    up ? "as wanted" : "NOT AS WANTED", down ? "MUTED AND POWERED DOWN" : "NOT ALL CONFIRMED");
		mark(M_AUDIO, up && down ? MARK_OK : MARK_FAIL);
		return false;
	}
	say("c2: level C2 for level D: option A, SMR 9/10 or the first free pair (icesmmu_smr), our own bank\n");
	if (!c2_setup()) {
		say("tone: REFUSED: C2 not set up (nothing written, see the c2 lines): no tone\n");
		mark(M_AUDIO, MARK_FAIL);
		return false;
	}
	tone_handle = c2_dsp_map(apps);
	c2_fault_report("after the map");
	c2_fsr_found = rd(c2.cb + 0x58);
	if (tone_handle == 0) {
		c2_teardown();
		say("tone: REFUSED: the DSP did not map C2's buffer (the SMMU was put back): no tone\n");
		mark(M_AUDIO, MARK_FAIL);
		return false;
	}
	c1 = audio_c1(apps, mode, &played);
	c2_fault_report("after the tone");
	c2_dsp_unmap(apps, tone_handle);
	c2_teardown();
	tone_handle = 0;
	say("tone: level D %s; back end (C1) %s; amplifiers muted and powered down, the graphs closed, the clock released, "
	    "the pins given back, the SMMU put back\n", played ? "PASS: THE TONE PLAYED" : "FAILED (see \"tone: FAIL\")",
	    c1 ? "PASS" : "FAILED");
	mark(M_AUDIO, c1 && played ? MARK_OK : MARK_FAIL);
	return played;
}

/*
 * ---- the ADSP service (boot-arg iceadsp=1): one DSP start shared by sound and the sensors -----------------------------
 * The kit's levels run once and end; the service keeps the DSP for its clients (hakios_iceland_adsp.h). Its thread, bound
 * to the highest-numbered processor as the kit's: waits for the first iceadsp_acquire(), starts the DSP as level 6 does
 * (adsp_reads, adsp_prepare, adsp_start), attaches GLINK with the level-11 routing and FastRPC's intents (IPCRTR 20,
 * adsp_apps 16, glink_ssr 8, fastrpcglink-apps-dsp 4), says HELLO on IPCRTR and then calls each client's ready(); from
 * then on it pumps GLINK every 2 ms: NEW_SERVER / DEL_SERVER and data to a registered port go to the client's callbacks,
 * RESUME_TX is answered, clients' tick() run, FastRPC is served when asked (iceadsp_frpc_serve: bank 8, the sensors PD
 * attached and kept, apps_std from the root), and every 100 ms the DSP's SMP2P word is read:
 *   fatal (or GLINK broken)  every client's crashed(), the DSP shut down, banks 8 / 7 back; started again after 1 s while
 *                            it has users -- after 3 failed starts or crashes it stays down (quarantined) for the boot;
 *   last release / the run's end (adsp_stop_req)  every client's stop() (messages allowed), DEL_CLIENT for every
 *                            registered port, 500 ms of pumping, GLINK closed (300 ms), the DSP stopped (dsp_stop), then
 *                            bank 8, then bank 7. The stop hook (hakios_iceland_adsp_stop) waits for exactly this.
 * Nothing runs without iceadsp=1, and iceadsp=1 is refused together with icedsp= (the kit owns the DSP then).
 * iceadsp_test=N (N s, 10..600): a built-in client that acquires, registers for the sensors' service 400, logs what it
 * hears and releases again -- the service's first tablet check.
 */
#define SVC_CLIENTS             8
#define SVC_REGS                8
#define SVC_PORT_FIRST          0x4001u         /* (the kit's level 11 uses 0x4000) */
#define SVC_FAILS_MAX           3

static LCK_GRP_DECLARE(svc_lck_grp, "iceadsp");
static LCK_MTX_DECLARE(svc_lock, &svc_lck_grp);
static struct iceadsp_client *svc_client[SVC_CLIENTS];
static struct iceadsp_client *volatile svc_busy;        /* the client whose callback runs now (release waits for it) */
static struct {
	struct iceadsp_client *c;
	iceadsp_server_t on_server;
	iceadsp_packet_t on_packet;
	uint32_t service, resume_node, resume_port;
	bool replayed, resume_due;
} svc_reg[SVC_REGS];
static volatile uint32_t svc_refs;
static unsigned svc_fails;      /* (starts at 3 - iceadsp_tries: no static more in __DATA, which is at its limit) */
static bool svc_enabled, svc_ready, svc_quarantined, svc_frpc_wanted, svc_frpc_done;
static thread_t svc_thread;
static char svc_frpc_root[96];

int
iceadsp_acquire(struct iceadsp_client *c)
{
	unsigned i, slot = SVC_CLIENTS;
	int r = 0;

	if (!svc_enabled || c == NULL) {
		return ENODEV;
	}
	lck_mtx_lock(&svc_lock);
	for (i = 0; i < SVC_CLIENTS && svc_client[i] != c; i++) {
		if (svc_client[i] == NULL && slot == SVC_CLIENTS) {
			slot = i;
		}
	}
	if (adsp_stop_req || svc_quarantined) {
		r = EBUSY;
	} else if (i < SVC_CLIENTS) {
		r = EALREADY;
	} else if (slot == SVC_CLIENTS) {
		r = ENOSPC;
	} else {
		c->is_ready = false;
		svc_client[slot] = c;
		svc_refs++;
	}
	lck_mtx_unlock(&svc_lock);
	say("service: %s %s (%u users)\n", c->name, r == 0 ? "acquired the DSP" : r == EBUSY ? "REFUSED (stopping or "
	    "quarantined)" : r == EALREADY ? "had it already" : "REFUSED (no room)", svc_refs);
	return r == EALREADY ? 0 : r;
}

void
iceadsp_release(struct iceadsp_client *c)
{
	bool had = false;

	lck_mtx_lock(&svc_lock);
	for (unsigned i = 0; i < SVC_CLIENTS; i++) {
		if (svc_client[i] == c) {
			svc_client[i] = NULL;
			svc_refs--;
			had = true;
		}
	}
	for (unsigned i = 0; i < SVC_REGS; i++) {
		if (svc_reg[i].c == c) {
			bzero(&svc_reg[i], sizeof(svc_reg[i]));
		}
	}
	lck_mtx_unlock(&svc_lock);
	while (svc_busy == c && current_thread() != svc_thread) {
		sleep_ms(1);
	}
	if (had) {
		say("service: %s released the DSP (%u users)\n", c->name, svc_refs);
	}
}

int
iceadsp_qrtr_register(struct iceadsp_client *c, uint32_t service, iceadsp_server_t on_server, iceadsp_packet_t on_packet,
    uint32_t *our_port)
{
	int r = ENOSPC;

	if (!svc_enabled) {
		return ENODEV;
	}
	lck_mtx_lock(&svc_lock);
	for (unsigned i = 0; i < SVC_REGS; i++) {
		if (svc_reg[i].c == NULL) {
			bzero(&svc_reg[i], sizeof(svc_reg[i]));
			svc_reg[i].c = c;
			svc_reg[i].service = service;
			svc_reg[i].on_server = on_server;
			svc_reg[i].on_packet = on_packet;
			*our_port = SVC_PORT_FIRST + i;
			r = 0;
			break;
		}
	}
	lck_mtx_unlock(&svc_lock);
	say("service: %s: QRTR service %u %s\n", c->name, service, r ? "NOT registered (no room)" : "registered");
	return r;
}

bool
iceadsp_qrtr_send(uint32_t our_port, uint32_t node, uint32_t port, const void *buf, uint32_t len)
{
	static bool told;

	if (current_thread() != svc_thread || q_ch == NULL || our_port < SVC_PORT_FIRST ||
	    our_port >= SVC_PORT_FIRST + SVC_REGS) {
		if (!told) {
			told = true;
			say("service: a QRTR send from outside the pump's callbacks (or before ready): refused\n");
		}
		return false;
	}
	return qrtr_send(QRTR_TYPE_DATA, our_port, node, port, buf, len);
}

int
iceadsp_frpc_serve(struct iceadsp_client *c, const char *root)
{
	if (!svc_enabled) {
		return ENODEV;
	}
	lck_mtx_lock(&svc_lock);
	strlcpy(svc_frpc_root, root != NULL ? root : frpc_root, sizeof(svc_frpc_root));
	svc_frpc_wanted = true;
	svc_frpc_done = false;
	lck_mtx_unlock(&svc_lock);
	say("service: %s asks for FastRPC (the sensors PD, files from %s)\n", c->name, svc_frpc_root);
	return 0;
}

/* the client in slot i, marked busy while its callback runs (NULL: none) */
static struct iceadsp_client *
svc_take(unsigned i)
{
	struct iceadsp_client *c;

	lck_mtx_lock(&svc_lock);
	c = svc_client[i];
	svc_busy = c;
	lck_mtx_unlock(&svc_lock);
	return c;
}

static void
svc_server(uint32_t service, uint32_t instance, uint32_t node, uint32_t port, bool gone)
{
	for (unsigned i = 0; svc_enabled && i < SVC_REGS; i++) {
		struct iceadsp_client *c;
		iceadsp_server_t fn;

		lck_mtx_lock(&svc_lock);
		c = svc_reg[i].c;
		fn = svc_reg[i].service == service ? svc_reg[i].on_server : NULL;
		svc_busy = fn != NULL ? c : NULL;
		lck_mtx_unlock(&svc_lock);
		if (fn != NULL) {
			fn(c, service, instance, node, port, gone);
		}
		svc_busy = NULL;
	}
}

static bool
svc_packet(uint32_t node, uint32_t port, uint32_t dst_port, const uint8_t *data, uint32_t len, bool confirm)
{
	unsigned i = dst_port - SVC_PORT_FIRST;
	struct iceadsp_client *c;
	iceadsp_packet_t fn;

	if (!svc_enabled || dst_port < SVC_PORT_FIRST || i >= SVC_REGS) {
		return false;
	}
	lck_mtx_lock(&svc_lock);
	c = svc_reg[i].c;
	fn = svc_reg[i].on_packet;
	if (c != NULL && confirm) {
		svc_reg[i].resume_due = true;   /* (answered from the pump's loop, not from inside the pump) */
		svc_reg[i].resume_node = node;
		svc_reg[i].resume_port = port;
	}
	svc_busy = fn != NULL ? c : NULL;
	lck_mtx_unlock(&svc_lock);
	if (c == NULL) {
		say("service: QRTR data for port %#x, which nobody holds: dropped\n", dst_port);
	} else if (fn != NULL) {
		fn(c, node, port, data, len);
	}
	svc_busy = NULL;
	return true;
}

/* the link's state back to a new DSP's (after a crash, before the next attach) */
static void
svc_link_reset(void)
{
	g_desc = g_tx = g_tx_size = g_rx = g_rx_size = 0;
	g_features = G_FEATURE_INTENT_REUSE;
	g_heard = g_said = 0;
	g_next_lcid = 1;
	g_agreed = g_broken = g_closing = false;
	bzero(g_chan, sizeof(g_chan));
	g_nchan = 0;
	bzero(g_rxi, sizeof(g_rxi));
	q_remote = QRTR_NODE_BCAST;
	q_packets = 0;
	q_hello_heard = q_hello_sent = false;
	bzero(q_srv, sizeof(q_srv));
	q_nsrv = 0;
	q_ch = NULL;
	svc_ready = false;
	g_svc_quiet = false;
}

/* a control packet {type, our node, port} from our port to the DSP's control port (RESUME_TX, DEL_CLIENT) */
static void
svc_ctrl(uint32_t type, uint32_t our_port, uint32_t node, uint32_t port)
{
	uint32_t pkt[5] = { type, QRTR_OUR_NODE, our_port, 0, 0 };

	(void)qrtr_send(type, our_port, node, port, pkt, sizeof(pkt));
}

static void
svc_pump_for(uint32_t ms)
{
	for (uint64_t t0 = now_us(); now_us() - t0 < ms * 1000ull && !g_broken;) {
		g_pump();
		sleep_ms(2);
	}
}

/* the stop (last release or the run's end): clients, their ports, GLINK, then the DSP and the banks */
static void
svc_down(bool crashed)
{
	uint64_t t0 = now_us();

	for (unsigned i = 0; i < SVC_CLIENTS; i++) {
		struct iceadsp_client *c = svc_take(i);

		if (c != NULL && c->is_ready && !crashed && c->stop != NULL) {
			c->stop(c);
		} else if (c != NULL && crashed && c->crashed != NULL) {
			c->crashed(c);
		}
		if (c != NULL) {
			c->is_ready = false;
		}
		svc_busy = NULL;
	}
	dsp_fwatch_look("clients stopped");     /* STAB3 (S-1) */
	if (!crashed && q_ch != NULL && !g_broken) {
		for (unsigned i = 0; i < SVC_REGS; i++) {
			if (svc_reg[i].c != NULL) {
				svc_ctrl(QRTR_TYPE_DEL_CLIENT, SVC_PORT_FIRST + i, q_remote, QRTR_PORT_CTRL);
			}
		}
		while (now_us() - t0 < 500000ull && !g_broken) {
			g_pump();
			sleep_ms(2);
		}
		dsp_fwatch_look("ports back");  /* STAB3 (S-1) */
		dsp_stop_first();               /* STAB (B-S2): with icedsp_stopfirst=1 the stop bit first */
		g_closing = true;
		for (unsigned i = 0; i < g_nchan; i++) {
			if (g_chan[i].lcid != 0 && !g_chan[i].close_acked) {
				(void)g_send(GC_CLOSE, g_chan[i].lcid, 0, NULL, 0);
			}
		}
		svc_pump_for(300);
	}
	svc_ready = false;
	q_ch = NULL;
	dsp_stop();
	banks_down();
	finish(!crashed);
	svc_frpc_done = false;          /* (done again after a restart) */
}

/*
 * the ready part of a life (svc_life's loop body, moved here unchanged by laneD so the share runs the same code): each
 * client's ready / tick, each registration's replay of the services already known and its RESUME_TX, the FastRPC turn
 */
static void
svc_serve(void)
{
	for (unsigned i = 0; i < SVC_CLIENTS; i++) {
		struct iceadsp_client *c = svc_take(i);

		if (c != NULL && !c->is_ready) {
			c->is_ready = true;
			if (c->ready != NULL) {
				c->ready(c);
			}
		} else if (c != NULL && c->tick != NULL) {
			c->tick(c);
		}
		svc_busy = NULL;
	}
	for (unsigned i = 0; i < SVC_REGS; i++) {
		uint32_t service = svc_reg[i].service;

		if (svc_reg[i].c != NULL && !svc_reg[i].replayed) {
			svc_reg[i].replayed = true;
			for (unsigned k = 0; k < q_nsrv; k++) {
				if (q_srv[k].service == service && !q_srv[k].gone && svc_reg[i].on_server != NULL &&
				    svc_reg[i].c != NULL) {
					svc_busy = svc_reg[i].c;
					svc_reg[i].on_server(svc_reg[i].c, service, q_srv[k].instance, q_srv[k].node,
					    q_srv[k].port, false);
					svc_busy = NULL;
				}
			}
		}
		if (svc_reg[i].c != NULL && svc_reg[i].resume_due) {
			svc_reg[i].resume_due = false;
			svc_ctrl(QRTR_TYPE_RESUME_TX, SVC_PORT_FIRST + i, svc_reg[i].resume_node, svc_reg[i].resume_port);
		}
	}
	if (svc_frpc_wanted && !svc_frpc_done) {
		svc_frpc_done = true;
		strlcpy(frpc_root, svc_frpc_root, sizeof(frpc_root));
		frpc_serve_forced = frpc_keep_forced = true;
		(void)frpc_level_22a(3);
	}
}

/*
 * ---- laneD: iceadsp_share=1 (or iceld=<ids> holding '2'), OFF by default ----------------------------------------------
 * 0z96 / 0z123: the sensors' service (iceadsp=1) was REFUSED beside the audio kit (icedsp=10), each wanting the DSP as
 * its own, so the light sensor and the rotation stayed off the installed line. With the share, the kit's thread keeps
 * the one DSP and its GLINK, and the service's clients ride on it: no second start, no second thread. The kit's loops
 * (glink_listen, and the sound service's when it runs) call svc_shared_poll after their pump: once QRTR's HELLO is out,
 * the service is READY on the kit's IPCRTR channel and the same svc_serve() as the service's own life runs (clients'
 * ready / tick, replays, RESUME_TX, FastRPC's sensors PD on bank 8 beside audio's bank 7). The kit's GLINK stays up until
 * the run's end instead of its 30 s look (the hold no longer stops the DSP), and at the end the clients are stopped
 * (or told of a crash) before GLINK closes.
 * The share's flag is a bit of svc_fails: no new __DATA (at its limit), and svc_main never runs while it is set.
 */
#define SVC_SHARED_BIT          0x80000000u
#define SVC_SHARED              ((svc_fails & SVC_SHARED_BIT) != 0)

int
iceadsp_share_on(void)
{
	uint32_t v = 0;

	if (!PE_parse_boot_argn("iceadsp_share", &v, sizeof(v))) {
		v = PE_iceland_laned('2') ? 1 : 0;
	}
	return v != 0;
}

static bool
svc_shared(void)
{
	return SVC_SHARED;
}

static void
svc_shared_init(uint32_t kit)
{
	svc_fails |= SVC_SHARED_BIT;
	strlcpy(svc_frpc_root, frpc_root, sizeof(svc_frpc_root));
	svc_frpc_wanted = true;         /* the sensors PD before the sound service (its one-off FastRPC turn blocks) */
	svc_frpc_done = false;
	svc_enabled = true;
	say("service: SHARED with the audio kit (iceadsp_share, icedsp=%u): clients ride its DSP once QRTR is up; FastRPC's "
	    "sensors PD first\n", kit);
}

static void
svc_shared_poll(struct gchan *ipcrtr)
{
	if (SVC_SHARED) {
		dsp_fwatch_tick();              /* STAB3 (S-1): the share's own 100 ms fatal look (read only) */
	}
	if (!SVC_SHARED || adsp_stop_req || g_broken) {
		return;
	}
	if (!svc_ready) {
		for (unsigned i = 0; ipcrtr == NULL && i < g_nchan; i++) {     /* (from the sound service's loop) */
			if (strcmp(g_chan[i].name, "IPCRTR") == 0 && g_chan[i].offered && !g_chan[i].closed) {
				ipcrtr = &g_chan[i];
			}
		}
		if (ipcrtr == NULL || !q_hello_sent) {
			return;
		}
		q_ch = ipcrtr;
		svc_thread = current_thread();
		svc_ready = true;
		say("service: READY (SHARED): the audio kit's GLINK, IPCRTR open, HELLO sent (the DSP is node %#x); %u user(s)\n",
		    q_remote, svc_refs);
	}
	svc_serve();
}

static void
svc_shared_end(bool crashed)
{
	uint64_t t0 = now_us();

	if (!SVC_SHARED || !svc_ready) {
		return;
	}
	for (unsigned i = 0; i < SVC_CLIENTS; i++) {
		struct iceadsp_client *c = svc_take(i);

		if (c != NULL && c->is_ready && !crashed && c->stop != NULL) {
			c->stop(c);
		} else if (c != NULL && crashed && c->crashed != NULL) {
			c->crashed(c);
		}
		if (c != NULL) {
			c->is_ready = false;
		}
		svc_busy = NULL;
	}
	dsp_fwatch_look("clients stopped");     /* STAB3 (S-1): the sensors off */
	if (!crashed && q_ch != NULL && !g_broken) {
		for (unsigned i = 0; i < SVC_REGS; i++) {
			if (svc_reg[i].c != NULL) {
				svc_ctrl(QRTR_TYPE_DEL_CLIENT, SVC_PORT_FIRST + i, q_remote, QRTR_PORT_CTRL);
			}
		}
		while (now_us() - t0 < 300000ull && !g_broken) {
			g_pump();
			sleep_ms(2);
		}
		dsp_fwatch_look(g_broken ? "ports back (GLINK broke)" : "ports back");  /* STAB3 (S-1) */
	}
	svc_ready = false;
	q_ch = NULL;
	say("service: SHARED: %s\n", crashed ? "the DSP went down: the clients were told" :
	    "the run ends: the clients stopped, their ports given back");
}

/* one life of the DSP: 0 stopped (last release or the run's end), 1 crashed */
static int
svc_life(void)
{
	struct gchan *ipcrtr = NULL;
	uint64_t hello_wait = 0, checked = now_us();

	svc_link_reset();
	g_level = 11;
	g_wanted[0].intents = 20;       /* IPCRTR 20, adsp_apps 16, glink_ssr 8, FastRPC 4: the 48 intents */
	g_wanted[3].intents = 4;
	if (!g_attach()) {
		svc_down(true);
		return 1;
	}
	while (!adsp_stop_req && svc_refs != 0) {
		g_pump();
		if (g_broken) {
			say("service: GLINK broke: taken as a crash\n");
			svc_down(true);
			return 1;
		}
		if (ipcrtr == NULL) {
			for (unsigned i = 0; i < g_nchan; i++) {
				if (strcmp(g_chan[i].name, "IPCRTR") == 0 && g_chan[i].offered && !g_chan[i].closed) {
					ipcrtr = &g_chan[i];
					hello_wait = now_us();
				}
			}
		}
		if (ipcrtr != NULL && !q_hello_sent && (q_hello_heard || now_us() - hello_wait > 200000ull)) {
			if (!qrtr_hello(ipcrtr)) {
				q_hello_sent = true;    /* (tried once) */
			}
		}
		if (!svc_ready && ipcrtr != NULL && q_hello_sent) {
			q_ch = ipcrtr;
			svc_ready = true;
			say("service: READY: GLINK up, IPCRTR open, HELLO sent (the DSP is node %#x)\n", q_remote);
			g_svc_quiet = true;     /* (the per-message GLINK / QRTR lines end here) */
		}
		if (svc_ready) {
			svc_serve();
		}
		if (now_us() - checked > 100000ull) {
			struct smp2p w;

			checked = now_us();
			if (their_words(&w) && (slave_kernel(&w) & DSP_FATAL)) {
				say("service: THE ADSP HAS GIVEN UP at %llu ms\n", now_us() / 1000);   /* (STAB3: its time) */
				crash_reason();
				svc_down(true);
				return 1;
			}
		}
		hakios_iceland_ipcc_dsp_wait(2, svc_ready, dsp_glink_waiting);  /* DSP1: icedsp_irq=1, once ready */
	}
	say("service: %s: stopping the DSP\n", adsp_stop_req ? "the run ends" : "no users left");
	svc_down(false);
	return 0;
}

/* a start as level 6's; false: the DSP is not up (everything given back) */
static bool
svc_start(void)
{
	int st;

	image_done(&main_image);
	image_done(&dtb_image);
	if (!image_find(&dtb_image) || !image_find(&main_image)) {
		say("service: an image is missing: the DSP stays down (nothing touched)\n");
		return false;
	}
	if (psci_smp_hvc) {
		say("service: PSCI is over hvc here: QEMU, not the Pad: the DSP's blocks are not touched\n");
		return false;
	}
	if (!adsp_reads() || !adsp_prepare(true)) {
		finish(false);
		return false;
	}
	st = adsp_start(true);
	if (st < 0) {
		finish(false);
		return false;
	}
	if (st == 0) {
		dsp_stop();
		finish(false);
		return false;
	}
	image_done(&main_image);        /* (both authenticated: the metadata pages are no longer TrustZone's) */
	image_done(&dtb_image);
	adsp_pack_drop();
	return true;
}

static void
svc_main(__unused void *parameter, __unused wait_result_t result)
{
	int last = ml_get_max_cpu_number();

	svc_thread = current_thread();
	if (last > 0 && cpu_to_processor(last) != PROCESSOR_NULL) {
		thread_bind(cpu_to_processor(last));
		thread_block(THREAD_CONTINUE_NULL);
	}
	say("service: up on cpu %d, waiting for the first user\n", cpu_number());
	(void)hakios_iceland_ipcc_start();      /* DSP1: icedsp_irq=1 (the SPI routed to this bound CPU) */
	while (!adsp_stop_req) {
		bool failed;

		if (svc_refs == 0 || svc_quarantined) {
			sleep_ms(20);
			continue;
		}
		say("service: starting the DSP for %u user(s)\n", svc_refs);
		failed = !svc_start() || svc_life() != 0;
		if (failed && ++svc_fails >= SVC_FAILS_MAX) {
			svc_quarantined = true;
			say("service: the last allowed start failed or crashed (iceadsp_tries): the DSP stays down for this boot "
			    "(quarantined)\n");
		} else if (failed) {
			for (int i = 0; i < 50 && !adsp_stop_req; i++) {
				sleep_ms(20);           /* 1 s before the next start */
			}
		}
	}
	adsp_thread_live = 0;
}

/* ---- iceadsp_test=N: a built-in client (the service's first check) ---- */
static struct iceadsp_client svc_test;
static uint32_t svc_test_port;
static unsigned svc_test_servers, svc_test_packets, svc_test_ticks;

static void
svc_test_ready(struct iceadsp_client *c)
{
	say("service test: %s: ready (%u QRTR services known)\n", c->name, q_nsrv);
}

static void
svc_test_tick(__unused struct iceadsp_client *c)
{
	svc_test_ticks++;
}

static void
svc_test_stop(struct iceadsp_client *c)
{
	say("service test: %s: stop (%u servers, %u packets, %u ticks)\n", c->name, svc_test_servers, svc_test_packets,
	    svc_test_ticks);
}

static void
svc_test_crashed(struct iceadsp_client *c)
{
	say("service test: %s: the DSP crashed\n", c->name);
}

static void
svc_test_server(__unused struct iceadsp_client *c, uint32_t service, uint32_t instance, uint32_t node, uint32_t port,
    bool gone)
{
	svc_test_servers++;
	say("service test: service %u instance %#x at %u:%u %s\n", service, instance, node, port, gone ? "gone" : "there");
}

static void
svc_test_packet(__unused struct iceadsp_client *c, uint32_t node, uint32_t port, __unused const uint8_t *data,
    uint32_t len)
{
	svc_test_packets++;
	say("service test: %u bytes from %u:%u\n", len, node, port);
}

static void
svc_test_main(void *parameter, __unused wait_result_t result)
{
	uint32_t secs = (uint32_t)(uintptr_t)parameter;

	svc_test.name = "iceadsp_test";
	svc_test.ready = svc_test_ready;
	svc_test.tick = svc_test_tick;
	svc_test.stop = svc_test_stop;
	svc_test.crashed = svc_test_crashed;
	sleep_ms(3000);
	if (iceadsp_acquire(&svc_test) != 0) {
		return;
	}
	(void)iceadsp_qrtr_register(&svc_test, SSC_QMI_SERVICE, svc_test_server, svc_test_packet, &svc_test_port);
	for (uint32_t ms = 0; ms < secs * 1000 && !adsp_stop_req; ms += 50) {
		sleep_ms(50);
	}
	if (!adsp_stop_req) {
		iceadsp_release(&svc_test);
	}
}

/*
 * iceadsp_pack_test=1: the pack's entries unpacked and checked, and the tar's members counted, in memory only -- no
 * register, no TrustZone, nothing of the DSP (QEMU's check of a pack-linked kernel).
 */
static void
adsp_pack_test(__unused void *parameter, __unused wait_result_t result)
{
	static const char *const names[] = { "adsp_dtb.mbn", "adsp.mbn", "sensors.tar" };
	const uint8_t *p, *tar = NULL;
	uint64_t n, tlen = 0, at = 0;
	unsigned members = 0;

	if (!adsp_pack_there()) {
		say("pack test: no pack in this kernel: nothing touched\n");
		return;
	}
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		bool ok = adsp_pack_entry(names[i], &p, &n);

		say("pack test: %s: %s (%llu B)\n", names[i], ok ? "OK" : "MISSING OR BAD", ok ? n : 0);
		if (ok && i == 2) {
			tar = p;
			tlen = n;
		}
	}
	while (tar != NULL && at + 512 <= tlen && tar[at] != 0) {
		uint64_t size = 0;

		for (int k = 124; k < 136 && tar[at + k] >= '0' && tar[at + k] <= '7'; k++) {
			size = size * 8 + (uint64_t)(tar[at + k] - '0');
		}
		members++;
		at += 512 + ((size + 511) & ~511ull);
	}
	say("pack test: sensors.tar holds %u members; sensors/sns_reg.conf %s\n", members,
	    adsp_pack_tar_member("sensors/sns_reg.conf", &p, &n) ? "found" : "not found");
}

static void
svc_init(void)
{
	uint32_t test = 0, tries = SVC_FAILS_MAX;
	thread_t thread;

	PE_parse_boot_argn("iceadsp_tries", &tries, sizeof(tries));
	svc_fails = SVC_FAILS_MAX - (tries < 1 ? 1 : tries > SVC_FAILS_MAX ? SVC_FAILS_MAX : tries);
	svc_enabled = true;
	adsp_used = 1;
	adsp_thread_live = 1;
	if (kernel_thread_start(svc_main, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	} else {
		adsp_thread_live = 0;
		svc_enabled = false;
		return;
	}
	if (PE_parse_boot_argn("iceadsp_test", &test, sizeof(test)) && test != 0) {
		test = test < 10 ? 10 : test > 600 ? 600 : test;
		if (kernel_thread_start(svc_test_main, (void *)(uintptr_t)test, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		}
	}
}

void
hakios_iceland_adsp_init(void)
{
	uint32_t stage = 0, marks_wanted = 1, amp = 0;
	thread_t thread;

	if (PE_parse_boot_argn("iceamp", &amp, sizeof(amp)) && amp != 0) {
		amp_thread_busy = true;
		if (kernel_thread_start(iceamp_thread, (void *)(uintptr_t)(amp > 2 ? 2 : amp), &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		} else {
			amp_thread_busy = false;
		}
	}
	{
		uint32_t svc = 0, kit = 0, pt = 0;

		if (PE_parse_boot_argn("iceadsp_pack_test", &pt, sizeof(pt)) && pt != 0 &&
		    kernel_thread_start(adsp_pack_test, NULL, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		}
		bool share = iceadsp_share_on() != 0;

		if ((PE_parse_boot_argn("iceadsp", &svc, sizeof(svc)) && svc != 0) || share) {
			if (PE_parse_boot_argn("icedsp", &kit, sizeof(kit)) && kit != 0 && share) {
				svc_shared_init(kit);   /* laneD: the kit below keeps the DSP; the clients ride on it */
			} else if (PE_parse_boot_argn("icedsp", &kit, sizeof(kit)) && kit != 0) {
				say("service: REFUSED: iceadsp=%u together with icedsp=%u (the kit's levels own the DSP): not started\n",
				    svc, kit);
			} else {
				svc_init();
				return;
			}
		}
	}
	if (!PE_parse_boot_argn("icedsp", &stage, sizeof(stage)) || stage == 0) {
		uint32_t lux_test = 0;

		if (PE_parse_boot_argn("icelux_test", &lux_test, sizeof(lux_test)) && lux_test != 0) {
			lux_selftest(lux_test);         /* (the light's receive path on made-up packets: no hardware) */
		}
		return;
	}
	if (stage > 11) {
		stage = 11;
	}
	PE_parse_boot_argn("icedsp_marks", &marks_wanted, sizeof(marks_wanted));
	marks_on = marks_wanted != 0;
	if (marks_on && kernel_thread_start(mark_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
	adsp_used = 1;
	adsp_thread_live = 1;
	if (kernel_thread_start(icedsp_thread, (void *)(uintptr_t)stage, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	} else {
		adsp_thread_live = 0;
	}
}
