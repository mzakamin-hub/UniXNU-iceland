/*
 * The OnePlus Pad 4's (iceland, SM8850P "kaanapali") UFS 4 storage, READ ONLY, through the host controller as U-Boot
 * left it. Only with boot-arg iceufs=N; without it nothing here is touched.
 *
 * U-Boot (v8, qcom-ufshcd) brings the controller and the link up (gear 5, 2 lanes, legacy doorbell mode) and keeps
 * one transfer request slot (tag 0) with one command descriptor of its own (drivers/ufs/ufs-uclass.c: utrdl, ucdl;
 * ufshci.h: 512-byte command and response UPIUs, 128 PRDT entries), rebuilt for every command it sends. This driver
 * borrows that slot for one command at a time: its 32-byte descriptor and the parts of the command descriptor used are
 * saved, the command is put in, the doorbell rung and polled, then everything saved is written back -- so the
 * controller and U-Boot's memory are as U-Boot left them when the loader returns. Nothing else is changed: no reset,
 * no UIC command (but the wake path's HIBERN8 exit when the link is found asleep, by wake_if_asleep), no
 * list base (but with iceufs_ownlist=1, below), no interrupt enable, no clock or power setting, no task management;
 * IS's completion bit is written back to clear only if this command set it.
 *
 * Read only by construction: commands are built here only as TEST UNIT READY, INQUIRY, READ CAPACITY(10/16) and
 * READ(10/16), all to LUN 0, data direction "device to host" or none, UPIU flags R or none; each is checked against
 * that list (ufs_permitted) after it is written into the slot and before the doorbell is rung. The one exception is
 * the wake path's START STOP UNIT (POWER CONDITION ACTIVE, no data) to the UFS device W-LU 0xd0, let through only
 * while wake() runs: a power-state command, not a storage write.
 *
 * Every value is the Pad's own: kaanapali.dtsi ufs_mem_hc: ufs@1d84000 ("std", 0x3000; "mcq" 0x1da0000 never
 * touched); UFSHCI register layout (U-Boot's ufshci.h, Linux's ufshci.h); U-Boot's log on this tablet: LUN 0 of the
 * SAMSUNG KLUEG4RHKF, 61853696 blocks of 4096 bytes.
 *
 *   iceufs=1  read only: the controller's registers (capabilities, version, status, enable, interrupts, list base,
 *             doorbell, run-stop, MCQ config) and U-Boot's slot 0 descriptor
 *   iceufs=2  ... and TEST UNIT READY, INQUIRY, READ CAPACITY(10/16) on LUN 0
 *   iceufs=3  ... and READ: blocks 0-1 (the GPT header at block 1: "EFI PART"), then 64 MB from block 0
 *             in 512 KB reads: speed and a checksum
 *   iceufs=4  ... and a READ-ONLY BLOCK DEVICE for iOS: the GPT of LUN 0 (header and table CRCs checked) and
 *             /dev/iceufs0 (the whole LUN), /dev/iceufs0sN (GPT entry N, numbered from 1 as on macOS), their
 *             character twins /dev/riceufs0, /dev/riceufs0sN; then a self-test through those nodes (below)
 *             iceufs_part=NAME the partition the self-test reads (default "userdata"; else entry 1)
 *
 * The block device never writes: open for writing gives EROFS, the strategy routine refuses any buffer that is not a
 * read (EROFS), the character device's write gives EROFS, DKIOCISWRITABLE says 0 -- and under all that the SCSI
 * whitelist still refuses anything but the five reads above. Reads go through one 512 KB buffer of this kernel's,
 * one command at a time (a mutex), and are copied out of it (normal memory); unaligned byte ranges are read as whole
 * 4 KB blocks. The self-test (iceufs=4) logs, prefixed "iceufs:": the partition list (names, first block, size --
 * never a GUID or a serial), the test partition's first block read through /dev/riceufs0sN and /dev/iceufs0sN and
 * compared with a direct read, "EFI PART" through /dev/riceufs0, three refused writes, and "SELF-TEST PASS"/"FAIL".
 *
 * The macOS root (plan S8-1, MACOS-REPLACES-BLISSROM.md): with iceufs=2 or more, once the unit is up (TEST UNIT READY,
 * INQUIRY and READ CAPACITY passed) and no icevar fence is set, hakios_iceland_ufs_root_read() hands LUN 0's blocks to
 * the kernel's UFS root transport (hakios-macos base/storage/NativeIcelandUfs.cpp, native-ufs-root=1), which finds
 * userdata in LUN 0's GPT and publishes its verified root windows. Those reads are READ(16) like every read here, through
 * the same slot, buffer and whitelist, one command at a time; nothing on this path can write. The root needs LUN 0
 * before there is a root, so its wait (hakios_iceland_ufs_root_wait) starts the probe thread if redwood_input_init, which
 * runs only after the root is mounted, has not yet: the thread runs once either way.
 *
 *   iceufs_ownlist=1  U-Boot's list is not borrowed: the list moves into a page of the kernel's (the list stopped while
 *                  its base changes; U-Boot's base back at the run's end), for when U-Boot's memory may have become
 *                  the kernel's (the A3 route: "U-Boot's list ... is inside the kernel's memory"). Host registers
 *                  only; the commands, the whitelist and the one slot are as without it.
 *   iceufs=4 started before the root (by the root's wait) keeps the self-test, which opens /dev nodes by path, until
 *                  redwood_input_init has run (the root and /dev mounted); the GPT list and the nodes come at once.
 *   iceufs_sha=FIRST:COUNT[,...]  with the root reader open: the SHA-256 of up to 12 ranges of LUN 0 (4096-byte blocks)
 *                  as read here, to compare with Fedora's read of the same blocks or with mk-userdata.py's manifest
 *   iceufs_hc=PA   the controller's physical address instead of the Pad's 0x1d84000: QEMU's UFS (-device ufs, a PCI
 *                  function), at the BAR U-Boot's ufs_pci gave it. MEM_CFG (MCQ, UFSHCI 4.0) is read only from a
 *                  controller of version 4.0 or later; earlier ones have no such register.
 *   iceufs_smmu=1  (the Pad's controller only) a read-only census of the apps SMMU's Global Register Space 0 for the
 *                  UFS's stream 0x60: its stream match registers and their S2CRs (dma_census). The DMA targets (the
 *                  data buffer's physical runs, U-Boot's descriptors) are said at every stage >= 2 without it.
 *   iceufs_native=1  (lane B, OFF by default) the native path: our own 32-slot list, the root's reads and the windows'
 *                  writes on up to 8 queued tags, completions by GIC SPI 265 (iceufs_irq=0: polled), UTRLCLR
 *                  recovery, auto-hibern8 (iceufs_ah8=0: none); iceufs_native=2 the same and a read-only bench. Every
 *                  command is judged by the same whitelist. See "the native path" below. Without it nothing of it runs.
 *
 * At loader return (osfmk/arm64/loader_return.c) hakios_iceland_ufs_close() lets a command in flight finish and
 * U-Boot's slot be put back before the other processors are stopped; nothing is borrowed after that.
 *
 * icevar (only with iceufs=2 and icevar=1|2; plan section 9.28): ONE image file on Fedora's btrfs
 * (/var/lib/iceland-xnu/var.img, NOCOW, uncompressed, not shared), placed by Fedora's arm step (icevar-prep): it writes
 * a header into the file's first 4 KB block -- magic, the partition's name / first block / size, the file's extents
 * as partition blocks, a write window in file blocks, a random tag made at that arm, the SHA-256 of the file's other
 * blocks, a CRC -- checks every extent by reading the raw partition, and gives the header's partition block and the tag
 * as boot-args (icevar_at=, icevar_tag=; all zero = not armed: nothing is done). This driver reads that block, checks
 * all of it against the GPT and the boot-args, and from then on READS ONLY INSIDE THE FILE (a fence in read_blocks).
 *   icevar=1  read only: the header, the extent list (logged), the file's blocks 1..N-1 read through the extents and
 *             hashed (must match the header's SHA-256), reads outside the file and a WRITE(16) inside the window refused
 *   icevar=2  ... and the WRITE TEST: exactly one 4 KB block (the window's first) written with WRITE(16) FUA, the cache
 *             synchronised, read back with FUA and compared; the neighbours and the header read again (unchanged).
 *             The whitelist lets a WRITE(16) through only in this mode, after the header was accepted, to LUN 0, flags
 *             W only, direction host to device, length = count x 4 KB, inside the window (never the header block),
 *             inside one extent, and within the boot's budget of one block; SYNCHRONIZE CACHE(10) only in this mode.
 *             Everything else is refused before the doorbell (self-tests: header, before / after the window, LUN 0
 *             block 0, two blocks, WRITE(10), LUN 1, and a second write once the budget is spent).
 *
 * S8-5, the data and log windows (MACOS-REPLACES-BLISSROM.md section 4: the owner's standing yes for exactly these two):
 *   iceufs_write=1  the kernel may write LUN 0 blocks 45587712..61591039 (userdata's inner GPT entry "data") and
 *                   61591040..61853183 ("log"), 4096 bytes each, and nothing else; see "the data and log windows" below.
 *                   Without it (the default) nothing is armed and the whitelist refuses every WRITE, as before S8-5.
 *
 * kit2 g-hw (D4): with the unit up, one "state:" line (query reads + DME_GET; iceufs_state=0 leaves it out) and, only with
 * native-ufs-wb (STOR-2: built in =1, native-ufs-wb=0 off), WriteBooster's three flags set when the Device descriptor
 * reports WriteBooster: see dev_state(). The whitelist takes those query requests (and STOR-2's READ DESCRIPTOR of the
 * Device descriptor) and nothing else of their kind (query_permitted).
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <kern/sched_prim.h>
#include <kern/startup.h>                /* INST18W3 K12: TUNABLE (iceufs_coh) */
#include <libkern/libkern.h>
#include <libkern/crc.h>
#include <libkern/crypto/sha2.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <miscfs/devfs/devfs.h>
#include <vm/memory_types.h>        /* kit1: VM_WIMG_WCOMB (iceufs_wclist) */
#include <vm/vm_kern.h>
#include <vm/vm_kern_xnu.h>
#include <pexpert/pexpert.h>
#include <pexpert/device_tree.h>
#include <sys/buf.h>
#include <sys/conf.h>
#include <sys/disk.h>
#include <sys/errno.h>
#include <sys/fcntl.h>
#include <sys/msgbuf.h>
#include <sys/proc.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <sys/uio.h>
#include <sys/vnode.h>
#include "hakios_iceland_ufs_nat.h"
#include "hakios_iceland_ufs_reset.h"     /* S2: iceufs_reset host reset (yz 94a0e4a5) */

/* (the prefix once, not in every format: the kernel's __TEXT must fit the collection's hole) */
#define say(fmt, ...) printf("%s" fmt, "iceufs: ", ##__VA_ARGS__)
#define LESSER_U32(a, b) ((uint32_t)(a) < (uint32_t)(b) ? (uint32_t)(a) : (uint32_t)(b))
#define LESSER_U64(a, b) ((uint64_t)(a) < (uint64_t)(b) ? (uint64_t)(a) : (uint64_t)(b))

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern void ml_io_unmap(vm_offset_t addr, vm_size_t sz);
extern uint64_t kvtophys(vm_offset_t va);
extern boolean_t ml_set_interrupts_enabled(boolean_t enable);
extern boolean_t ml_at_interrupt_context(void);
extern boolean_t oslog_is_safe(void);
extern bool bsd_log_lock(bool safe);
extern void bsd_log_unlock(void);

void hakios_iceland_ufs_init(void);
void hakios_iceland_ufs_close(void);
int hakios_iceland_ufs_root_wait(uint32_t ms, uint64_t *blocks);
int hakios_iceland_ufs_root_read(uint64_t lba, uint32_t blocks, void *dst);
/* S8-5: the data window for the Data store (hakios-macos base/storage/NativeIcelandUfs.cpp) */
int hakios_iceland_ufs_win_data(uint64_t *first, uint64_t *blocks);
int hakios_iceland_ufs_win_write(uint64_t lba, uint32_t blocks, const void *src);
int hakios_iceland_ufs_win_sync(void);
int hakios_iceland_ufs_win_unmap_open(uint64_t first, uint64_t blocks, uint32_t *most);
int hakios_iceland_ufs_win_unmap(uint64_t lba, uint64_t blocks);
unsigned hakios_iceland_ufs_gpt_check(void);

#define UFSHC_PHYS              0x01d84000UL
#define UFSHC_SIZE              0x3000UL
#define REG_CAP                 0x00
#define REG_VER                 0x08
#define REG_IS                  0x20
#define REG_IE                  0x24
#define REG_HCS                 0x30
#define REG_HCE                 0x34
#define REG_UTRLBA              0x50
#define REG_UTRLBAU             0x54
#define REG_UTRLDBR             0x58
#define REG_UTRLRSR             0x60
#define REG_MEM_CFG             0x300
#define IS_UTRCS                (1u << 0)
#define HCS_UTRLRDY             (1u << 1)
/* the wake path: UFSHCI's UIC registers and bits, as Linux's include/ufs/ufshci.h names them */
#define REG_AHIT                0x18    /* REG_AUTO_HIBERNATE_IDLE_TIMER (logged only) */
#define REG_UICCMD              0x90
#define REG_UCMDARG1            0x94
#define REG_UCMDARG2            0x98
#define REG_UCMDARG3            0x9c
#define IS_UE                   (1u << 2)       /* UIC_ERROR */
#define IS_UPMS                 (1u << 4)       /* UIC_POWER_MODE */
#define IS_UHXS                 (1u << 5)       /* UIC_HIBERNATE_EXIT */
#define IS_UHES                 (1u << 6)       /* UIC_HIBERNATE_ENTER */
#define IS_ULLS                 (1u << 7)       /* UIC_LINK_LOST */
#define IS_UCCS                 (1u << 10)      /* UIC_COMMAND_COMPL */
#define HCS_DP                  (1u << 0)       /* DEVICE_PRESENT */
#define HCS_UCRDY               (1u << 3)       /* UIC_COMMAND_READY */
#define HCS_UPMCRS(h)           (((h) >> 8) & 7)        /* UIC_POWER_MODE_CHANGE_REQ_STATUS: 1 = PWR_LOCAL */
#define UPMCRS_PWR_LOCAL        1
#define UIC_DME_HIBER_ENTER     0x17
#define UIC_DME_HIBER_EXIT      0x18
#define WLUN_UFS_DEVICE         0xd0            /* UFS_UPIU_UFS_DEVICE_WLUN */

#define UTRD_SIZE               32
#define UCD_CMD                 0
#define UCD_RESP                512
#define UCD_PRDT                1024
#define UCD_SIZE                (1024 + 128 * 16)
#define PRDT_MAX                128
#define BLOCK                   4096
#define BUF_SIZE                (512 * 1024)
#define BUF_BLOCKS              (BUF_SIZE / BLOCK)
#define MAX_PARTS               128     /* GPT entries looked at (minor 1..128; minor 0 = the whole LUN) */

static vm_offset_t hc, utrd, ucd;
static uint64_t utrd_pa, ucd_pa;
static uint64_t hc_pa = UFSHC_PHYS;     /* iceufs_hc= on QEMU */
static volatile int root_state;         /* hakios_iceland_ufs_root_read: 0 not yet, 1 up, -1 never */
static uint64_t n_root_reads;
static vm_offset_t buffer;              /* BUF_SIZE of ours, one PRDT entry per page */
static volatile bool devfs_up;          /* redwood_input_init ran: the root and /dev are there (the self-test's paths) */

/*
 * iceufs_ownlist=1: the transfer request list in a page of the kernel's instead of U-Boot's (when U-Boot's memory may
 * have become the kernel's: on the A3 route DarwinBoot's outside table can hand U-Boot's EfiBootServicesCode to the
 * adoption). One kernel page, normal memory: the list at +0 (slot 0 used, U-Boot's layout: response at +512 B, 512 B;
 * PRDT at +1024 B), the command descriptor at +4096; cleaned and invalidated around every command (desc_sync), as the
 * data buffer is. The list base is changed only with the list stopped (UTRLRSR 0, UFSHCI 5.3), and U-Boot's is put
 * back at the run's end (hakios_iceland_ufs_close). Host registers only: nothing is written to the unit.
 */
#define OWN_UCD                 4096
static vm_offset_t own_va;
static uint64_t own_pa;
static uint32_t uboot_utrlba, uboot_utrlbau;

static void
desc_sync(void)
{
	if (own_va == 0) {
		return;
	}
	for (vm_offset_t l = own_va; l < own_va + OWN_UCD + UCD_SIZE; l += 64) {
		__asm__ volatile ("dc civac, %0" : : "r" (l) : "memory");
	}
	__asm__ volatile ("dsb sy" ::: "memory");
}

/* one command at a time through the one slot and the one buffer */
static LCK_GRP_DECLARE(iceufs_grp, "iceufs");
static LCK_MTX_DECLARE(iceufs_mtx, &iceufs_grp);
static uint32_t saved_utrd[UTRD_SIZE / 4], saved_ucd[(UCD_PRDT + PRDT_MAX * 16) / 4];  /* (under the mutex) */
static volatile uint32_t in_run;        /* a command is in the slot (for hakios_iceland_ufs_close) */
static volatile bool closing, dead;
static uint64_t n_rung, n_refused, n_read_bytes, n_dev_reads, n_write_refused;
static uint64_t lun_blocks;             /* READ CAPACITY(16): last block + 1 */
/* S8-5: the two windows the kernel may write (see "the data and log windows" below), LUN 0 blocks of 4096 bytes */
#define W_DATA                  45587712ULL     /* the data window's first block: userdata's inner GPT entry "data" */
#define W_LOG                   61591040ULL     /* the log window's first ("log"), the data window's end */
#define W_END                   61853184ULL     /* the log window's end */
static volatile bool win_armed;         /* iceufs_write=1 and every check passed: WRITE may pass, inside one window */
static uint64_t n_refusals;             /* every refusal of the whitelist, each logged ("REFUSED: ...") */
static uint64_t n_wtest_refused;        /* the write self-test's own refusals (win_selftest) */

/* icevar: the image file's place, from its own header (checked); all under iceufs_mtx once set */
#define VAR_MAGIC               "ICELAND-VARIMG01"
#define VAR_EXT_AT              256
#define VAR_MAX_EXT             ((BLOCK - 4 - VAR_EXT_AT) / 24)
struct var_ext {
	uint64_t file_block, part_block, blocks;
};
static struct {
	uint64_t lun_first, part_blocks;        /* the partition (GPT, = the header's) */
	uint64_t fs_first, fs_blocks;           /* the btrfs device in it (header v2: Fedora's dm-linear; v1: all of it) */
	uint32_t version;
	uint64_t self;                          /* the header's partition block */
	uint64_t file_blocks, w_first, w_blocks;
	uint32_t n;
	struct var_ext ext[VAR_MAX_EXT];
	uint8_t tag[16], sha[32];
	char part[40];
	bool fence;                             /* reads only inside the file */
	bool write_armed;                       /* icevar=2, header accepted: WRITE(16) may pass the whitelist */
	uint32_t budget;                        /* blocks that may still be written in this boot */
	uint64_t n_written, n_wrefused;
} var;

static inline uint32_t
rd(vm_offset_t a)
{
	return *(volatile uint32_t *)a;
}

static inline void
wr(vm_offset_t a, uint32_t v)
{
	*(volatile uint32_t *)a = v;
}

static uint64_t
now_us(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000;
}

static uint32_t
le32(const uint8_t *p)
{
	return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t
le64(const uint8_t *p)
{
	return le32(p) | (uint64_t)le32(p + 4) << 32;
}

static uint64_t
fnv(const uint8_t *p, size_t n)
{
	uint64_t h = 0xcbf29ce484222325ULL;

	for (size_t i = 0; i < n; i++) {
		h = (h ^ p[i]) * 0x100000001b3ULL;
	}
	return h;
}

/*
 * U-Boot's descriptors must lie outside the kernel's own memory: its window, the boot_args physBase/memSize the kernel
 * manages (gPhysBase, gPhysSize), and the pages it adopted outside the window (memory outside the span,
 * osfmk/arm64/arm_vm_init.c), which the pmap manages like the window's. Not /chosen dram-base and dram-size: since D1
 * they are DRAM's whole span, as iBoot gives them, which holds U-Boot's memory too.
 */
extern unsigned long gPhysBase, gPhysSize;
extern boolean_t pmap_valid_page(ppnum_t pn);

static bool
outside_window(uint64_t pa, uint64_t size)
{
	if (gPhysSize == 0 || size == 0 || pa + size < pa) {
		return false;
	}
	if (pa < (uint64_t)gPhysBase + gPhysSize && pa + size > gPhysBase) {
		return false;
	}
	for (uint64_t page = trunc_page_64(pa); page < pa + size; page += PAGE_SIZE) {
		if (pmap_valid_page((ppnum_t)atop_64(page))) {
			return false;
		}
	}
	return true;
}

/* ---- commands --------------------------------------------------------------------------------------------------- */

struct cmd {
	uint8_t upiu[32];
	uint32_t length;                /* expected data, bytes */
	bool read;
	bool write;                     /* host to device (icevar=2 only; the whitelist decides) */
};

static void
put_be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

static uint32_t
be32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint64_t
be64(const uint8_t *p)
{
	return (uint64_t)be32(p) << 32 | be32(p + 4);
}

/* LUN blocks [lba, lba + n) lie inside one extent of the image file (and, with `window`, inside the write window) */
static bool
var_inside(uint64_t lba, uint64_t n, bool window)
{
	if (n == 0 || lba + n < lba) {
		return false;
	}
	for (uint32_t i = 0; i < var.n; i++) {
		const struct var_ext *e = &var.ext[i];
		uint64_t f0 = e->file_block, f1 = e->file_block + e->blocks;

		if (window) {
			f0 = f0 > var.w_first ? f0 : var.w_first;
			f1 = f1 < var.w_first + var.w_blocks ? f1 : var.w_first + var.w_blocks;
			if (f0 >= f1) {
				continue;
			}
		}
		uint64_t l0 = var.lun_first + e->part_block + (f0 - e->file_block), l1 = l0 + (f1 - f0);

		if (lba >= l0 && lba + n <= l1) {
			return true;
		}
	}
	return false;
}

/* a WRITE(16) as it sits in the slot: only under icevar=2, inside the window, within the budget */
static bool
var_write_permitted(const uint8_t *u, uint32_t dw0)
{
	uint64_t lba = be64(u + 18);
	uint32_t count = be32(u + 26);

	return var.write_armed && var.budget != 0 && (dw0 >> 25 & 3) == 1 && (u[1] & 0x60) == 0x20 && count != 0 &&
	       count <= var.budget && count <= BUF_BLOCKS && be32(u + 12) == count * BLOCK && var_inside(lba, count, true);
}

/* S8-5: LUN 0 blocks [lba, lba + n) lie wholly inside ONE of the two windows (a range across both is inside neither) */
static bool
win_inside(uint64_t lba, uint64_t n)
{
	return n != 0 && lba + n > lba && ((lba >= W_DATA && lba + n <= W_LOG) || (lba >= W_LOG && lba + n <= W_END));
}

/*
 * S8-5: a WRITE(10) or WRITE(16) as it sits in the slot: armed (iceufs_write=1, every check passed), not closing, data
 * direction host to device, UPIU flag W only, 1..128 blocks (one buffer), length = blocks x 4096, inside one window.
 * (LUN 0 and the command type are checked by the caller before.)
 */
static bool
win_permitted(const uint8_t *u, uint32_t dw0)
{
	bool ten = u[16] == 0x2a;
	uint64_t lba = ten ? be32(u + 18) : be64(u + 18);
	uint32_t count = ten ? (uint32_t)u[23] << 8 | u[24] : be32(u + 26);

	return win_armed && !closing && (dw0 >> 25 & 3) == 1 && (u[1] & 0x60) == 0x20 && count != 0 && count <= BUF_BLOCKS &&
	       be32(u + 12) == count * BLOCK && win_inside(lba, count);
}

static void
make(struct cmd *c, const uint8_t *cdb, unsigned cdb_len, uint32_t length)
{
	bzero(c, sizeof(*c));
	c->upiu[0] = 0x01;                      /* COMMAND */
	c->upiu[1] = length ? 0x40 : 0x00;      /* R */
	c->upiu[2] = 0;                         /* LUN 0 */
	c->upiu[3] = 0;                         /* task tag = slot 0 */
	put_be32(c->upiu + 12, length);         /* expected data transfer length */
	memcpy(c->upiu + 16, cdb, cdb_len);
	c->length = length;
	c->read = length != 0;
}

static bool waking;                     /* the wake path's START STOP UNIT is in the slot (wake) */
static bool rst_active(void);           /* S2: a host reset runs now (defined with the native path) */
static bool rst_can_recover(void);      /* S2: native on, snapshot taken, not dead/running */
static bool nat_recover_locked(void);   /* S2: iceufs_mtx held; false when off / already running / failed */
/* iceufs_native=1 (see "the native path" below): our own list is in; false (the default) = everything as before */
static volatile bool nat_on;

/*
 * stor-1 (6 Dec 2026): UNMAP of the Data store's freed pages. STORAGE WRITE: IT DISCARDS BLOCKS. iceufs_trim=1 turns it on;
 * K4T (8 Dec): built in =1 (pexpert/arm/pe_builtin_args.c), iceufs_trim=0 on a line turns it off, and then nothing here ever
 * passes the whitelist.
 * Port of yzddmr6/onepluspad-2pro-macos c7c8bc3 "storage: unmap the Data store's freed pages on UFS" (yzddmr6,
 * BSD-2-Clause-Patent: drivers/soc/ufs/RootUnmap.h ufsUnmapSupport / ufsUnmapCommand / ufsUnmapAllowed, RootCommands.h
 * hostIssue's check of the UNMAP in the slot, NativeUfs.cpp native_ufs_store_unmap_open / _unmap), written for this
 * driver's whitelist. The command is SBC-4 UNMAP (42h) with PARAMETER LIST LENGTH 24 and ONE block descriptor.
 *   The range: hakios_iceland_ufs_win_unmap_open(first, blocks) is given the store's page area by the Data store (the
 *     archive's NativeRamBlock: window block persist::pageBlock(pages, 0) and up) ONCE; it is kept only when it lies in
 *     [W_DATA + 2, W_LOG): inside the data window (userdata's inner GPT entry "data", bound to the disk by win_check),
 *     above the store's header block and at least one bitmap block. Never the log window, never anything below W_DATA
 *     (LUN 0's GPT, the boot-chain partitions, Linux's, the owner's other data), never another LUN (the whitelist
 *     refuses every command to a LUN other than 0; the boot LUNs are never addressed).
 *   The whitelist (unmap_permitted, on the command as it sits in the slot AND on the parameter list as it sits in the
 *     one buffer the controller sends it from): only while hakios_iceland_ufs_win_unmap has it in tag 0 (trim.now, under
 *     iceufs_mtx), the windows armed (iceufs_write=1 and every GPT check passed), not closing, the native list, LUN 0,
 *     flags W only, data host to device, exactly 24 bytes, the CDB all zero but its opcode and list length (no ANCHOR, no
 *     group), the list's lengths 22 / 16 and its reserved bytes zero, 1..trim.max blocks, and the descriptor's blocks
 *     wholly inside [trim.lo, trim.hi). Anything else is refused before the doorbell and said ("REFUSED: op 0x42 ...").
 *   Support is asked of LUN 0 as Linux's sd asks it (facts: READ CAPACITY(16) byte 14 bit 7 LBPME; Block Limits VPD B0h
 *     MAXIMUM UNMAP LBA COUNT / BLOCK DESCRIPTOR COUNT nonzero; Logical Block Provisioning VPD B2h LBPU when the page is
 *     there). Per command: the unit's MAXIMUM UNMAP LBA COUNT, at most TRIM_MOST blocks (128 MiB: our cap, so one command
 *     stays short; iceufs_tmo's write deadline, 30 s, is its wait).
 * The self-tests' UNMAP (win_selftest, nat_selftest: op 0x42 at W_TEST) stays refused in every boot.
 */
#define TRIM_LIST               24u
#define TRIM_MOST               32768u
#define TRIM_FULL_EVERY         20u     /* P123-91: iceufs_trimskip's boots with the whole sweep: every 20th */
static struct {
	uint64_t lo, hi;                /* LUN 0 blocks an UNMAP may name: [lo, hi); lo 0: closed */
	uint32_t max;                   /* blocks per command */
	bool now;                       /* hakios_iceland_ufs_win_unmap's command is in tag 0 (iceufs_mtx) */
	uint64_t n_failed;
	uint64_t skip_until;            /* P123-91: iceufs_trimskip: until this time every request is answered "done" and sent nowhere */
	uint64_t n_skipped, n_skipped_blocks;
	bool said_skip;
} trim;
static uint32_t log_boot_no;            /* P123-91: this boot's number in the log window's tag ("iceland-xnu boot N"); 0 until it is open */

static bool
unmap_permitted(const uint8_t *u, uint32_t dw0, const uint8_t *list)
{
	uint64_t lba;
	uint32_t n;

	if (!trim.now || !win_armed || closing || !nat_on || trim.lo < W_DATA + 2 || trim.hi > W_LOG || trim.lo >= trim.hi ||
	    list == NULL || (dw0 >> 25 & 3) != 1 || u[1] != 0x20 || u[3] != 0 || be32(u + 12) != TRIM_LIST) {
		return false;
	}
	for (unsigned i = 17; i < 32; i++) {            /* the CDB after its opcode: PARAMETER LIST LENGTH 24, the rest 0 */
		if (u[i] != (i == 24 ? TRIM_LIST : 0)) {
			return false;
		}
	}
	if (be32(list) != ((TRIM_LIST - 2) << 16 | 16) || be32(list + 4) != 0 || be32(list + 20) != 0) {
		return false;
	}
	lba = be64(list + 8);
	n = be32(list + 16);
	return n != 0 && n <= trim.max && lba >= trim.lo && lba < trim.hi && n <= trim.hi - lba;
}

/* the UNMAP of n blocks at lba: the command, and its 24-byte parameter list (one block descriptor) into list */
static void
trim_cmd(struct cmd *c, uint8_t *list, uint64_t lba, uint32_t n)
{
	bzero(list, TRIM_LIST);
	list[1] = TRIM_LIST - 2;                /* UNMAP DATA LENGTH */
	list[3] = 16;                           /* UNMAP BLOCK DESCRIPTOR DATA LENGTH: one descriptor */
	put_be32(list + 8, (uint32_t)(lba >> 32));
	put_be32(list + 12, (uint32_t)lba);
	put_be32(list + 16, n);
	bzero(c, sizeof(*c));
	c->upiu[0] = 0x01;                      /* COMMAND */
	c->upiu[1] = 0x20;                      /* W */
	put_be32(c->upiu + 12, TRIM_LIST);
	c->upiu[16] = 0x42;                     /* UNMAP */
	c->upiu[16 + 8] = TRIM_LIST;            /* PARAMETER LIST LENGTH */
	c->length = TRIM_LIST;
	c->write = true;
}
static bool wb_setting;                 /* kit2 g-hw: native-ufs-wb=1's SET FLAG is in the slot (dev_state) */
static uint8_t *desc_out;               /* STOR-2: where run() copies a READ DESCRIPTOR's data (128 B; dev_state only) */

/*
 * kit2 g-hw (D4): a QUERY REQUEST UPIU (transaction 0x16) as it sits in the slot. Layout and codes: JESD220, as the owner's
 * Linux a2e1ea44d3c3 names them (include/ufs/ufs.h:132-133 query functions, :141-188 flag and attribute IDNs, :463-471
 * opcodes; drivers/ufs/core/ufshcd.c ufshcd_query_flag / _attr: LUN 0, no data segment, no data direction). Let through:
 * READ ATTRIBUTE (0x03, standard read request 0x01) of bCurrentPowerMode 0x02, bActiveICCLevel 0x03, bBackgroundOpStatus
 * 0x05, the WriteBooster attributes 0x1C-0x1F; READ FLAG (0x05) of fBackgroundOpsEn 0x04 and the WriteBooster flags
 * 0x0E-0x10; index 0, selector 0. One write: SET FLAG (0x06, standard write request 0x81) of 0x0E, 0x0F or 0x10, index 0,
 * only while dev_state() sends it under native-ufs-wb=1. Never a descriptor, a WRITE ATTRIBUTE, a CLEAR or TOGGLE FLAG.
 */
static bool
query_permitted(const uint8_t *u, uint32_t dw0)
{
	uint8_t op = u[12], idn = u[13];

	if ((dw0 >> 28) != 1 || (dw0 >> 25 & 3) != 0 || u[1] != 0 || u[2] != 0 || u[10] != 0 || u[11] != 0 || u[14] != 0 ||
	    u[15] != 0) {
		return false;
	}
	if (u[5] == 0x01 && op == 0x03) {
		return idn == 0x02 || idn == 0x03 || idn == 0x05 || (idn >= 0x1c && idn <= 0x1f);
	}
	if (u[5] == 0x01 && op == 0x05) {
		return idn == 0x04 || (idn == 0x01 && rst_active()) || (idn >= 0x0e && idn <= 0x10);
	}
	if (u[5] == 0x01 && op == 0x01) {
		/* STOR-2: READ DESCRIPTOR of the Device descriptor (IDN 0) only, at most 128 bytes (its data come in the response) */
		return idn == 0x00 && u[16] == 0 && u[17] == 0 && u[18] == 0 && u[19] != 0 && u[19] <= 128;
	}
	return (u[5] == 0x81 && op == 0x06 && wb_setting && idn >= 0x0e && idn <= 0x10) ||
	       (u[5] == 0x81 && op == 0x06 && rst_active() && idn == 0x01); /* S2: SET FLAG fDeviceInit */
}

/* the whitelist: the UPIU as it sits in the slot, and the descriptor's dword 0 */
static bool
ufs_permitted(const uint8_t *u, uint32_t dw0)
{
	uint8_t op = u[16];
	uint32_t dir = dw0 >> 25 & 3;

	if (u[0] == 0x16) {
		return query_permitted(u, dw0);         /* kit2 g-hw (D4) */
	}
	if (u[0] == 0x00) {
		/* S2: NOP OUT (zero UPIU, no CDB, no data) on tag 0, only while a reset runs */
		return rst_active();
	}
	if (u[0] != 0x01 || (dw0 >> 28) != 1) {
		return false;
	}
	if (u[2] != 0) {
		/* the one command not to LUN 0: wake's START STOP UNIT, POWER CONDITION ACTIVE, to the UFS device W-LU, no data */
		return waking && u[2] == WLUN_UFS_DEVICE && op == 0x1b && u[16 + 4] == 0x10 && (u[16 + 1] & 1) == 0 &&
		       dir == 0 && (u[1] & 0x60) == 0 && be32(u + 12) == 0;
	}
	if (op == 0x2a || op == 0x8a) { /* WRITE(10) / WRITE(16): icevar=2's window (16 only), or S8-5's two windows */
		return (op == 0x8a && var_write_permitted(u, dw0)) || win_permitted(u, dw0);
	}
	if (op == 0x35) {               /* SYNCHRONIZE CACHE(10): icevar=2 or S8-5 armed only, no data */
		return (var.write_armed || win_armed) && dir == 0 && (u[1] & 0x60) == 0;
	}
	if (op == 0x42) {               /* UNMAP: iceufs_trim=1's, tag 0, the Data store's page area only (unmap_permitted) */
		return unmap_permitted(u, dw0, (const uint8_t *)buffer);
	}
	if ((u[1] & 0x20) || dir == 1 /* host to device */) {
		return false;
	}
	switch (op) {
	case 0x00:      /* TEST UNIT READY */
	case 0x12:      /* INQUIRY */
	case 0x25:      /* READ CAPACITY(10) */
	case 0x28:      /* READ(10) */
	case 0x88:      /* READ(16) */
		return true;
	case 0x9e:      /* SERVICE ACTION IN(16): only READ CAPACITY(16) */
		return (u[17] & 0x1f) == 0x10;
	default:
		return false;
	}
}

static unsigned said_fail;

/*
 * P123-90 D1 (confirm review of 22 Dec): iceufs_late=<bits>, code default 0, not built in (0 = as 4e84e4c8).
 * Bit 1: on the root's start route (iceufs_startwait=0) a command in slot 0 may take 5 s until the unit has answered
 * TEST UNIT READY (7.19 gave a silent unit its 3 s of wait plus 2 s), and READ CAPACITY(16) gets TEST UNIT READY's
 * tries (it had one). Every later command has its 2 s again. Off: the bit not set, or iceufs_startwait=3000.
 */
static uint32_t run_us = 2000000;       /* a command's time in slot 0 (run) */
static uint32_t ufs_late;               /* iceufs_late */

static const char *nat_run0(const struct cmd *c, uint8_t *response);
static int nat_rw(uint64_t lba, uint64_t blocks, uint8_t *p, bool write, uint32_t cap);
static int nat_rw_fua(uint64_t lba, uint64_t blocks, uint8_t *p, bool write, uint32_t cap, bool fua);
static int nat_mq_read(uint32_t m, uint64_t off, uint8_t *dst, uint64_t len);   /* UP-ufsmq: 0 done, -1 not taken */
static uint32_t nat_mq_chunk(void);                                            /* UP-ufsmq: bytes a /dev read takes at once */
static bool nat_q31(void);                       /* GAIN8 item 8, iceufs_q31 (the block above nat_barrier_enter) */
static void nat_barrier_enter(void);
static void nat_barrier_leave(bool synced);

/* one command through slot 0, U-Boot's descriptors saved and put back; 0 or why not. Called with iceufs_mtx held. */
static const char *
run(const struct cmd *c, uint8_t *response)
{
	uint32_t prdt = 0, dw0, ocs, is_before;
	uint8_t check[32];
	const char *problem = NULL;
	uint64_t t0;
	boolean_t intr;

	LCK_MTX_ASSERT(&iceufs_mtx, LCK_MTX_ASSERT_OWNED);
	in_run = 1;
	__asm__ volatile ("dmb sy" ::: "memory");
	if (closing || dead) {
		in_run = 0;
		return dead ? "the slot was left stuck earlier: not used any more" : "the run is ending";
	}
	if (!(rd(hc + REG_UTRLRSR) & 1) || (rd(hc + REG_UTRLDBR) & 1) || !(rd(hc + REG_HCS) & HCS_UTRLRDY)) {
		in_run = 0;
		return "the list is not running, or slot 0 is busy";
	}
	if (nat_on) {
		/* iceufs_native=1: tag 0 of our own list, the same whitelist (nat_prepare) */
		problem = nat_run0(c, response);
		in_run = 0;
		return problem;
	}
	if (c->read || c->write) {
		prdt = (c->length + PAGE_SIZE - 1) / PAGE_SIZE;
		if (c->length > BUF_SIZE || prdt > PRDT_MAX) {
			in_run = 0;
			return "too long";
		}
		/* (a write's data reach memory here: clean + invalidate) */
		for (vm_offset_t l = buffer; l < buffer + c->length; l += 64) {
			__asm__ volatile ("dc civac, %0" : : "r" (l) : "memory");
		}
		__asm__ volatile ("dsb sy" ::: "memory");
	}
	for (unsigned i = 0; i < UTRD_SIZE / 4; i++) {
		saved_utrd[i] = rd(utrd + 4 * i);
	}
	for (unsigned i = 0; i < (UCD_PRDT + 16 * (prdt ? prdt : 1)) / 4; i++) {
		saved_ucd[i] = rd(ucd + 4 * i);
	}
	/* the command UPIU and the response area */
	for (unsigned i = 0; i < 32; i += 4) {
		wr(ucd + UCD_CMD + i, (uint32_t)c->upiu[i] | (uint32_t)c->upiu[i + 1] << 8 | (uint32_t)c->upiu[i + 2] << 16 |
		    (uint32_t)c->upiu[i + 3] << 24);
	}
	for (unsigned i = 0; i < 64; i += 4) {
		wr(ucd + UCD_RESP + i, 0);
	}
	for (uint32_t e = 0; e < prdt; e++) {
		uint64_t pa = kvtophys(buffer + e * PAGE_SIZE);
		uint32_t bytes = LESSER_U32(c->length - e * PAGE_SIZE, PAGE_SIZE);

		wr(ucd + UCD_PRDT + 16 * e, (uint32_t)pa);
		wr(ucd + UCD_PRDT + 16 * e + 4, (uint32_t)(pa >> 32));
		wr(ucd + UCD_PRDT + 16 * e + 8, 0);
		wr(ucd + UCD_PRDT + 16 * e + 12, bytes - 1);
	}
	/* the descriptor: storage command, direction, no interrupt; OCS invalid; U-Boot's offsets kept, our count */
	dw0 = 1u << 28 | (c->read ? 2u << 25 : c->write ? 1u << 25 : 0);
	wr(utrd + 0, dw0);
	wr(utrd + 4, 0);
	wr(utrd + 8, 0x0f);
	wr(utrd + 12, 0);
	wr(utrd + 28, (saved_utrd[7] & 0xffff0000u) | prdt);
	__asm__ volatile ("dsb sy" ::: "memory");
	for (unsigned i = 0; i < 32; i++) {
		check[i] = *(volatile uint8_t *)(ucd + UCD_CMD + i);
	}
	if (!ufs_permitted(check, rd(utrd))) {
		n_refused++;
		if (check[16] == 0x8a || check[16] == 0x2a || (check[1] & 0x20)) {
			var.n_wrefused++;
		}
		/* S8-5: every refusal said (the first 256 of a boot; all are counted): op, LUN, LBA of a 10/16-byte CDB, bytes */
		if (n_refusals++ < 256) {
			uint8_t op = check[16];

			say("REFUSED: op %#x LUN %#x LBA %llu, %u B\n", op, check[2], (op & 0xe0) == 0x20 ? (uint64_t)be32(check + 18) :
			    (op & 0xe0) == 0x80 ? be64(check + 18) : 0, be32(check + 12));
		}
		problem = "REFUSED by the whitelist (nothing rung)";
		goto restore;
	}
	if (check[16] == 0x8a) {
		/* the budget is spent as the doorbell is rung, whatever the outcome */
		var.budget -= be32(check + 26);
		var.n_written += be32(check + 26);
	}
	desc_sync();            /* (iceufs_ownlist: our descriptors to memory before the controller reads them) */
	is_before = rd(hc + REG_IS) & IS_UTRCS;
	intr = ml_set_interrupts_enabled(FALSE);
	wr(hc + REG_UTRLDBR, 1);
	(void)ml_set_interrupts_enabled(intr);
	n_rung++;
	for (t0 = now_us(); rd(hc + REG_UTRLDBR) & 1;) {
		if (now_us() - t0 > run_us) {
			break;
		}
	}
	if (rd(hc + REG_UTRLDBR) & 1) {
		/* (U-Boot's own way out of a stuck slot is a clear; this one is left to it, and said) */
		problem = run_us > 2000000 ? "no completion within 5 s (slot 0 still rung; iceufs_late)" :
		    "no completion within 2 s (slot 0 still rung)";
		dead = true;
		goto restore_soft;
	}
	if (!is_before && (rd(hc + REG_IS) & IS_UTRCS)) {
		wr(hc + REG_IS, IS_UTRCS);
	}
	desc_sync();            /* (iceufs_ownlist: the controller's OCS and response, not stale lines) */
	ocs = rd(utrd + 8) & 0xff;
	for (unsigned i = 0; i < 64; i++) {
		response[i] = *(volatile uint8_t *)(ucd + UCD_RESP + i);
	}
	if (desc_out != NULL && c->upiu[0] == 0x16 && c->upiu[12] == 0x01) {
		/* STOR-2: the descriptor's data segment follows the 32-byte response header (the area is 512 B) */
		for (unsigned i = 0; i < 128; i++) {
			desc_out[i] = *(volatile uint8_t *)(ucd + UCD_RESP + 32 + i);
		}
	}
	if (ocs != 0) {
		problem = "the controller reports an error (OCS)";
	} else if (response[6] != 0 || response[7] != 0) {
		problem = "the device reports an error (response / SCSI status)";
	}
	if (problem != NULL && said_fail++ < 8) {
		say("  OCS %#x, response %#x, status %#x, sense key %#x asc %#x/%#x\n", ocs, response[6], response[7],
		    response[32 + 2 + 2] & 0xf, response[32 + 2 + 12], response[32 + 2 + 13]);
	}
	if (c->read) {
		for (vm_offset_t l = buffer; l < buffer + c->length; l += 64) {
			__asm__ volatile ("dc civac, %0" : : "r" (l) : "memory");
		}
	}
restore:
	for (unsigned i = 0; i < (UCD_PRDT + 16 * (prdt ? prdt : 1)) / 4; i++) {
		wr(ucd + 4 * i, saved_ucd[i]);
	}
	for (unsigned i = 0; i < UTRD_SIZE / 4; i++) {
		wr(utrd + 4 * i, saved_utrd[i]);
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	in_run = 0;
	return problem;
restore_soft:
	/* the slot may still be read by the controller: only the descriptor's header goes back later, by U-Boot */
	__asm__ volatile ("dmb sy" ::: "memory");
	in_run = 0;
	return problem;
}

/*
 * ---- the wake path (S8 survey section 4 row 2) -------------------------------------------------------
 * pudding (Xiaomi 17, SM8850; scripts/pudding_ufs.c.txt:1775-1832, 1994-2050) wakes the unit before its first command:
 * HIBERN8 exit, START STOP UNIT (ACTIVE) to the UFS device W-LU 0xd0, TEST UNIT READY retries, then READ CAPACITY.
 * Re-implemented here from the UFSHCI register layout (Linux include/ufs/ufshci.h, ufshcd.c ufshcd_uic_pwr_ctrl and
 * ufshcd_set_dev_pwr_mode: cmd[4] = UFS_ACTIVE_PWR_MODE << 4), used ONLY when the controller's own record says the
 * link is asleep: IS shows a HIBERN8 enter (UHES) and no exit since (UHXS), with the device present and UIC ready.
 * U-Boot leaves the link active (S8-2 on the tablet: IS 0, HCS 0x10f), so on today's route this never runs.
 * TEST UNIT READY retried up to 5 times.
 */
/* one UIC power-mode command (HIBERN8 enter / exit) and its completion; 0 or why not; iceufs_mtx held */
static const char *
uic(uint32_t cmd, uint32_t *result)
{
	uint32_t want = IS_UCCS | (cmd == UIC_DME_HIBER_ENTER ? IS_UHES : IS_UHXS), stale, is, hcs;
	uint64_t t0;

	LCK_MTX_ASSERT(&iceufs_mtx, LCK_MTX_ASSERT_OWNED);
	*result = ~0u;
	if (!(rd(hc + REG_HCS) & HCS_UCRDY)) {
		return "UCRDY 0";
	}
	stale = rd(hc + REG_IS) & want;
	if (stale != 0) {
		wr(hc + REG_IS, stale);         /* (write 1 to clear) old completions, so this command's are seen */
	}
	wr(hc + REG_UCMDARG1, 0);
	wr(hc + REG_UCMDARG2, 0);
	wr(hc + REG_UCMDARG3, 0);
	__asm__ volatile ("dsb sy" ::: "memory");
	wr(hc + REG_UICCMD, cmd);
	for (t0 = now_us(); (rd(hc + REG_IS) & want) != want && now_us() - t0 < 500000;) {
	}
	is = rd(hc + REG_IS);
	hcs = rd(hc + REG_HCS);
	*result = rd(hc + REG_UCMDARG2) & 0xff;
	/* this command's bits cleared; after an enter, UHES stays: it is the record the detection reads */
	wr(hc + REG_IS, is & (cmd == UIC_DME_HIBER_ENTER ? IS_UCCS : IS_UCCS | IS_UHXS | IS_UHES | IS_UPMS));
	/* (the problems are short: the kernel's __TEXT must fit the collection's hole) */
	if ((is & want) != want) {
		return "timeout";
	}
	if (*result != 0) {
		return "UCMDARG2 error";
	}
	if (HCS_UPMCRS(hcs) != UPMCRS_PWR_LOCAL || (is & (IS_UE | IS_ULLS))) {
		return "not PWR_LOCAL, or UE/ULLS";
	}
	return NULL;
}

/* the wake path's lines: one format each kind ("wake: STEP: RESULT (#) HCS IS" / "wake: STEP: RESULT (tries)") */
#define WAKE_UIC_LINE           "wake: %s: %s (%#x) HCS %#x IS %#x\n"
#define WAKE_CMD_LINE           "wake: %s: %s (%u)\n"
#define WAKE_STATE_LINE         "wake: %s: HCS %#x IS %#x AHIT %#x\n"

/* the unit woken as pudding does it; 0 or why not; iceufs_mtx held */
static const char *
wake(void)
{
	static const uint8_t ssu[6] = { 0x1b, 0, 0, 0, 0x10, 0 }, tur[6] = { 0x00 };
	uint8_t response[64];
	uint32_t result;
	const char *problem;
	struct cmd c;
	unsigned tries;

	problem = uic(UIC_DME_HIBER_EXIT, &result);
	say(WAKE_UIC_LINE, "H8 exit", problem ? problem : "ok", result, rd(hc + REG_HCS), rd(hc + REG_IS));
	if (problem != NULL) {
		/* S2: a failed Hibern8 exit goes to the host reset when the native path has a snapshot */
		if (rst_can_recover() && nat_recover_locked()) {
			printf("ufsrst: H8 exit recovered by reset\n");
		} else {
			return problem;
		}
	}
	make(&c, ssu, 6, 0);
	c.upiu[2] = WLUN_UFS_DEVICE;
	waking = true;
	for (tries = 1; tries <= 3; tries++) {
		problem = run(&c, response);
		if (problem == NULL || dead) {
			break;
		}
		delay_for_interval(10, NSEC_PER_MSEC);
	}
	waking = false;
	say(WAKE_CMD_LINE, "SSU ACTIVE W-LU 0xd0", problem ? problem : "ok", LESSER_U32(tries, 3));
	make(&c, tur, 6, 0);
	for (tries = 1; tries <= 10; tries++) {
		problem = run(&c, response);
		if (problem == NULL || dead) {
			break;
		}
		delay_for_interval(20, NSEC_PER_MSEC);
	}
	say(WAKE_CMD_LINE, "TUR", problem ? problem : "ok", LESSER_U32(tries, 10));
	return problem;
}

/* before the first command: the wake path if the link is asleep ; iceufs_mtx held */
static void
wake_if_asleep(void)
{
	uint32_t hcs, is, result;
	const char *problem;

	hcs = rd(hc + REG_HCS);
	is = rd(hc + REG_IS);
	if (!(hcs & HCS_DP) || !(hcs & HCS_UCRDY) || !(is & IS_UHES) || (is & IS_UHXS)) {
		/* "awake": no UIC command is sent */
		say(WAKE_STATE_LINE, "awake", hcs, is, rd(hc + REG_AHIT));
		return;
	}
	/* asleep: device present, UIC ready, IS shows a HIBERN8 enter and no exit since */
	say(WAKE_STATE_LINE, "ASLEEP, waking", hcs, is, rd(hc + REG_AHIT));
	problem = wake();
	say(WAKE_CMD_LINE, problem ? problem : "awake", "end", 0);
}

/*
 * ---- kit2 g-hw (D4): the device's state line and native-ufs-wb ----------------------------------------------------
 * UniXNU-piano c4a95a9a / 2d857249 (package/NativeUfs/RootDevice.h, RootCommands.h hostQuery; no licence: the facts only,
 * written fresh): once the unit is up, read the device's power mode, ICC level, background-operations state, the three
 * WriteBooster flags and four WriteBooster attributes (query requests, query_permitted above), and the link as the boot
 * firmware left it (UniPro PA attributes through DME_GET: linux a2e1ea44d3c3 include/ufs/unipro.h:155-171 PA_TXGEAR 0x1568,
 * PA_ACTIVETXDATALANES 0x1560, PA_PWRMODE 0x1571, PA_ACTIVERXDATALANES 0x1580, PA_RXGEAR 0x1583; ufshci.h:316-330
 * UIC_ARG_MIB = attribute << 16, DME_GET 0x01; ufshcd.c:4442 ufshcd_dme_get_attr: the value in UCMDARG3). One line,
 * "iceufs: state: ...". Reads only: the device's state is not changed.
 *   iceufs_state=0  no state line (default 1, with iceufs=2 or more and the unit up: piano logs it every boot)
 *   native-ufs-wb   (STOR-2: built in =1, owner yes 7 Dec; native-ufs-wb=0 off; only when the Device descriptor reports
 *                   WriteBooster, see below) WriteBooster on as Linux
 *                   ufshcd_configure_wb (ufshcd.c:396-407): SET FLAG fWriteBoosterEn 0x0E, then fWBBufferFlushDuringHibernate
 *                   0x10, then fWriteBoosterBufferFlushEn 0x0F, index 0 (the shared buffer: WB_BUF_MODE_SHARED, ufs.h:380-381),
 *                   each only when it reads 0 and read back after. Refused (nothing written) unless all three flags read
 *                   and dCurrentWriteBoosterBufferSize (0x1F) at index 0 reads non-zero: a shared buffer the device has. The
 *                   flags are volatile: a reset of the device clears them (Linux sets them at every probe and reset).
 */
static const char *
query(uint8_t func, uint8_t op, uint8_t idn, uint32_t *value)
{
	uint8_t response[64];
	const char *problem;
	struct cmd c;

	bzero(&c, sizeof(c));
	c.upiu[0] = 0x16;                       /* QUERY REQUEST, task tag 0, LUN 0, no data segment */
	c.upiu[5] = func;
	c.upiu[12] = op;
	c.upiu[13] = idn;
	problem = run(&c, response);
	if (problem == NULL && (response[0] != 0x36 || response[12] != op || response[13] != idn)) {
		problem = "not its QUERY RESPONSE";
	}
	if (problem == NULL) {
		*value = be32(response + 20);   /* the value field (a flag: its last byte) */
	}
	return problem;
}

/* one UniPro attribute by DME_GET (the wake path's UIC registers); iceufs_mtx held */
static bool
dme_get(uint16_t attr, uint32_t *value)
{
	uint32_t is;
	uint64_t t0;

	if (!(rd(hc + REG_HCS) & HCS_UCRDY)) {
		return false;
	}
	if (rd(hc + REG_IS) & IS_UCCS) {
		wr(hc + REG_IS, IS_UCCS);
	}
	wr(hc + REG_UCMDARG1, (uint32_t)attr << 16);
	wr(hc + REG_UCMDARG2, 0);
	wr(hc + REG_UCMDARG3, 0);
	__asm__ volatile ("dsb sy" ::: "memory");
	wr(hc + REG_UICCMD, 0x01);              /* DME_GET */
	for (t0 = now_us(); !((is = rd(hc + REG_IS)) & IS_UCCS) && now_us() - t0 < 100000;) {
	}
	wr(hc + REG_IS, is & IS_UCCS);
	*value = rd(hc + REG_UCMDARG3);
	return (is & IS_UCCS) && (rd(hc + REG_UCMDARG2) & 0xff) == 0;
}

static void
dev_state(void)
{
	/* op 3 READ ATTRIBUTE, op 5 READ FLAG: [0] power, [1] icc, [2] bkops status, [3] bkops on, [4..6] flags 0x0E 0x0F
	 * 0x10, [7..10] attributes 0x1C 0x1D 0x1E 0x1F */
	static const uint8_t ops[11] = { 3, 3, 3, 5, 5, 5, 5, 3, 3, 3, 3 };
	static const uint8_t idns[11] = { 0x02, 0x03, 0x05, 0x04, 0x0e, 0x0f, 0x10, 0x1c, 0x1d, 0x1e, 0x1f };
	static const uint16_t pa[5] = { 0x1568, 0x1560, 0x1583, 0x1580, 0x1571 };
	static const uint8_t wb_idn[3] = { 0x0e, 0x10, 0x0f }, wb_at[3] = { 4, 6, 5 };
	uint32_t v[11], l[5], failed = 0, want = 0, on = 1, sets = 0, bad = 0, before[3], after[3], wb_type = ~0u, wb_units = ~0u;

	if (PE_parse_boot_argn("iceufs_state", &on, sizeof(on)) && on == 0) {
		return;
	}
	for (unsigned i = 0; i < 11; i++) {
		v[i] = ~0u;
		if (dead || query(0x01, ops[i], idns[i], &v[i]) != NULL) {
			v[i] = ~0u;
			failed |= 1u << i;
		}
	}
	for (unsigned i = 0; i < 5; i++) {
		if (!dme_get(pa[i], &l[i])) {
			l[i] = ~0u;
			failed |= 1u << (11 + i);
		}
	}
	say("state: power %#x icc %#x bkops %#x/%#x wb %#x flush %#x flush-h8 %#x wb-flush-st %#x avail %#x life %#x size %#x; "
	    "link tx G%d x%d rx G%d x%d mode %#x (unread %#x)\n", v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10],
	    (int)l[0], (int)l[1], (int)l[2], (int)l[3], l[4], failed);
	/*
	 * STOR-2 (7 Dec, owner: "yes for writebooster"): built in =1, native-ufs-wb=0 the off switch (the house word; the
	 * built-in list's native-ufs-wb=1 says the same). Sheng's way first: ShengUfs (02a67a7 main, 57f031c feat/macos,
	 * f020bd6, 9d527ae) has no WriteBooster code at all, its query path is RootCommands.h hostQuery; so the method is
	 * lenzhang f51637c9 docs/drivers/ufs.md section 14 (native-ufs-wb=1: the three flags, index 0, each read first and
	 * read back) and JESD220 (UFS 3.1 / 4.0). The device's support is read first, from the Device descriptor (READ
	 * DESCRIPTOR IDN 0): dExtendedUFSFeaturesSupport at 0x4F bit 8 (WriteBooster), bWriteBoosterBufferType at 0x54
	 * (0 LU-dedicated, 1 shared), dNumSharedWriteBoosterBufferAllocUnits at 0x55. Runtime flags only: no buffer is
	 * configured, nothing provisioned (no WRITE DESCRIPTOR / ATTRIBUTE: the whitelist has none).
	 */
	want = 1;
	(void)PE_parse_boot_argn("native-ufs-wb", &want, sizeof(want));
	if (want == 0) {
		say("wb: native-ufs-wb=0: WriteBooster left as found (wb %#x flush %#x flush-h8 %#x)\n", v[4], v[5], v[6]);
		return;
	}
	{
		uint8_t d[128], q[32];
		uint32_t ext = ~0u, units = ~0u, type = ~0u, dlen = 0;
		const char *dp;
		struct cmd c;

		bzero(d, sizeof(d));
		bzero(&c, sizeof(c));
		c.upiu[0] = 0x16;               /* QUERY REQUEST: standard read, READ DESCRIPTOR, Device (IDN 0), 128 B at most */
		c.upiu[5] = 0x01;
		c.upiu[12] = 0x01;
		c.upiu[13] = 0x00;
		c.upiu[19] = 128;
		desc_out = d;
		dp = dead ? "the slot is dead" : run(&c, q);
		desc_out = NULL;
		if (dp == NULL && (q[0] != 0x36 || q[12] != 0x01 || q[13] != 0x00)) {
			dp = "not its QUERY RESPONSE";
		}
		if (dp == NULL) {
			dlen = (uint32_t)q[10] << 8 | q[11];    /* the data segment's length */
			dlen = dlen < d[0] ? dlen : d[0];       /* and the descriptor's own bLength */
			if (dlen >= 0x59) {
				ext = be32(d + 0x4f);
				type = d[0x54];
				units = be32(d + 0x55);
			}
		}
		if (dp != NULL || dlen < 0x59 || !(ext & (1u << 8))) {
			say("wb: supported 0 (%s; descriptor %u B, ext features %#x): enabled 0, nothing set (native-ufs-wb=1)\n",
			    dp != NULL ? dp : dlen < 0x59 ? "descriptor too short for WriteBooster" : "the device reports no WriteBooster",
			    dlen, ext);
			return;
		}
		if ((failed & 0x470) != 0 || v[10] == 0) {
			say("wb: supported 1, buffer type %u (%s), shared units %u, current buffer %#x: enabled 0, nothing set: %s\n", type,
			    type == 1 ? "shared" : "LU-dedicated", units, v[10], (failed & 0x470) ? "a flag or the buffer size unread" :
			    "no shared WriteBooster buffer (size 0 at index 0)");
			return;
		}
		wb_type = type;
		wb_units = units;
	}
	for (unsigned k = 0; k < 3; k++) {
		uint32_t x = 0;

		before[k] = after[k] = v[wb_at[k]] & 0xff;
		if (before[k] == 1 || dead) {
			continue;
		}
		sets++;
		wb_setting = true;
		if (query(0x81, 0x06, wb_idn[k], &x) != NULL) {
			wb_setting = false;
			bad++;
			continue;
		}
		wb_setting = false;
		if (query(0x01, 0x05, wb_idn[k], &x) == NULL) {
			after[k] = x & 0xff;
		}
		if (after[k] != 1) {
			bad++;
		}
	}
	say("native-ufs-wb=1: wb %u->%u flush-h8 %u->%u flush %u->%u, %u set, %u failed\n", before[0], after[0], before[1],
	    after[1], before[2], after[2], sets, bad);
	/* STOR-2: the one summary line (avail: bAvailableWriteBoosterBufferSize 0x1D, in 10 % steps; life 0x1E) */
	say("wb: supported 1, enabled %u, buffer type %u (%s), shared units %u, current buffer %#x, avail %u0 %%, life %#x, "
	    "flush %u, flush-h8 %u (native-ufs-wb=1)\n", after[0] == 1 && bad == 0 ? 1u : 0u, wb_type, wb_type == 1 ? "shared" :
	    "LU-dedicated", wb_units, v[10], v[8] & 0xff, v[9], after[2], after[1]);
}

/* READ(16) of blocks [lba, lba + blocks) of LUN 0 into the buffer (fua: from the medium); iceufs_mtx held */
static const char *
read_blocks_fua(uint64_t lba, uint32_t blocks, bool fua)
{
	uint8_t cdb[16] = { 0x88 }, response[64];
	struct cmd c;
	const char *problem;

	if (blocks == 0 || blocks > BUF_BLOCKS || (lun_blocks != 0 && (lba >= lun_blocks || blocks > lun_blocks - lba))) {
		return "out of the unit's range";
	}
	if (var.fence && !var_inside(lba, blocks, false)) {
		return "outside the image file (icevar's read fence; nothing rung)";
	}
	cdb[1] = fua ? 0x08 : 0;
	for (int i = 0; i < 8; i++) {
		cdb[2 + i] = (uint8_t)(lba >> (56 - 8 * i));
	}
	put_be32(cdb + 10, blocks);
	make(&c, cdb, 16, blocks * BLOCK);
	problem = run(&c, response);
	if (problem == NULL) {
		n_read_bytes += (uint64_t)blocks * BLOCK;
	}
	return problem;
}

static const char *
read_blocks(uint64_t lba, uint32_t blocks)
{
	return read_blocks_fua(lba, blocks, false);
}

/*
 * WRITE(16) with FUA of the buffer's first blocks to [lba, lba + blocks) of LUN 0 (lun: 0 except in a refusal
 * self-test); iceufs_mtx held. Built here, judged by the whitelist in the slot (var_write_permitted).
 */
static const char *
write_blocks_lun(uint64_t lba, uint32_t blocks, uint8_t lun)
{
	uint8_t cdb[16] = { 0x8a, 0x08 }, response[64];
	struct cmd c;

	if (blocks == 0 || blocks > BUF_BLOCKS) {
		return "too long";
	}
	for (int i = 0; i < 8; i++) {
		cdb[2 + i] = (uint8_t)(lba >> (56 - 8 * i));
	}
	put_be32(cdb + 10, blocks);
	bzero(&c, sizeof(c));
	c.upiu[0] = 0x01;
	c.upiu[1] = 0x20;                       /* W */
	c.upiu[2] = lun;
	put_be32(c.upiu + 12, blocks * BLOCK);
	memcpy(c.upiu + 16, cdb, 16);
	c.length = blocks * BLOCK;
	c.write = true;
	return run(&c, response);
}

static const char *
write_blocks(uint64_t lba, uint32_t blocks)
{
	return write_blocks_lun(lba, blocks, 0);
}

/* ---- the block device ------------------------------------------------------------------------------------------- */

struct part {
	uint64_t first;                 /* in 4 KB blocks of LUN 0 */
	uint64_t blocks;                /* 0: no such minor */
	char name[37];
	uint8_t guid[16];               /* the entry's unique GUID as the GPT stores it (S8-5: userdata's is checked) */
};
static uint8_t gpt_head[2][92];         /* S8-5: LUN 0's and userdata's GPT headers as checked (win_check) */
static struct part parts[MAX_PARTS + 1];       /* [0]: the whole LUN */
static uint32_t bsize[MAX_PARTS + 1];           /* the block size each device is counted in (spec_open sets 512) */
static uint32_t used_parts;
static int bmajor = -1, cmajor = -1;
static bool dev_ready;
static const char pfx[16] = "iceufs";

/* bytes [off, off + len) of minor m into dst (kernel memory), whatever their alignment */
static int
dev_read(uint32_t m, uint64_t off, uint8_t *dst, uint64_t len)
{
	const struct part *p = &parts[m];
	uint64_t size = p->blocks * BLOCK;

	if (off > size || len > size - off) {
		return EINVAL;
	}
	if (nat_mq_read(m, off, dst, len) == 0) {
		return 0;               /* UP-ufsmq (iceufs_mq=N only): the queue, straight into dst; -1 = the old way below */
	}
	while (len > 0) {
		uint64_t lba = off / BLOCK, skip = off % BLOCK, n;
		uint32_t nb = (uint32_t)LESSER_U64((skip + len + BLOCK - 1) / BLOCK, BUF_BLOCKS);
		const char *problem;

		n = LESSER_U64(len, (uint64_t)nb * BLOCK - skip);
		lck_mtx_lock(&iceufs_mtx);
		problem = read_blocks(p->first + lba, nb);
		if (problem == NULL) {
			memcpy(dst, (const void *)(buffer + skip), (size_t)n);     /* our own buffer: normal memory */
			n_dev_reads++;
		}
		lck_mtx_unlock(&iceufs_mtx);
		if (problem != NULL) {
			if (said_fail++ < 8) {
				say("read of %s blocks %llu+%u: %s\n", m ? p->name : "LUN 0", lba, nb, problem);
			}
			return EIO;
		}
		dst += n;
		off += n;
		len -= n;
	}
	return 0;
}

static bool
minor_ok(dev_t dev)
{
	uint32_t m = (uint32_t)minor(dev);

	return dev_ready && m <= MAX_PARTS && parts[m].blocks != 0;
}

static int
ice_open(dev_t dev, int flags, __unused int devtype, __unused proc_t p)
{
	if (!minor_ok(dev)) {
		return ENXIO;
	}
	if (flags & FWRITE) {
		n_write_refused++;
		return EROFS;           /* never opened for writing, block or character */
	}
	return 0;
}

static int
ice_close(__unused dev_t dev, __unused int flags, __unused int devtype, __unused proc_t p)
{
	return 0;
}

static void
ice_strategy(buf_t bp)
{
	uint32_t m = (uint32_t)minor(buf_device(bp));
	uint64_t offset, len, size;
	caddr_t va = NULL;
	int error;

	if (!(buf_flags(bp) & B_READ)) {
		n_write_refused++;
		buf_seterror(bp, EROFS);         /* this device never writes */
		buf_biodone(bp);
		return;
	}
	if (!minor_ok(buf_device(bp))) {
		buf_seterror(bp, ENXIO);
		buf_biodone(bp);
		return;
	}
	size = parts[m].blocks * BLOCK;
	offset = (uint64_t)buf_blkno(bp) * bsize[m];
	len = buf_count(bp);
	if (offset >= size) {
		buf_seterror(bp, offset == size ? 0 : EINVAL);
		buf_setresid(bp, buf_count(bp));
		buf_biodone(bp);
		return;
	}
	if (offset + len > size) {
		len = size - offset;
	}
	error = buf_map(bp, &va);
	if (error == 0) {
		error = dev_read(m, offset, (uint8_t *)va, len);
		(void)buf_unmap(bp);
	}
	buf_setresid(bp, (uint32_t)(buf_count(bp) - (error ? 0 : len)));
	if (error) {
		buf_seterror(bp, error);
	}
	buf_biodone(bp);
}

static int
ice_ioctl(dev_t dev, u_long cmd, caddr_t data, __unused int fflag, __unused proc_t p)
{
	uint32_t m = (uint32_t)minor(dev);

	if (!minor_ok(dev)) {
		return ENXIO;
	}
	switch (cmd) {
	case DKIOCGETBLOCKSIZE:
		*(uint32_t *)data = bsize[m];
		return 0;
	case DKIOCSETBLOCKSIZE:
		/* spec_open counts the device in 512-byte blocks and sets its size back; reads go by byte here */
		if (*(uint32_t *)data < 512 || *(uint32_t *)data > BLOCK ||
		    (*(uint32_t *)data & (*(uint32_t *)data - 1)) != 0) {
			return EINVAL;
		}
		bsize[m] = *(uint32_t *)data;
		return 0;
	case DKIOCGETPHYSICALBLOCKSIZE:
		*(uint32_t *)data = BLOCK;
		return 0;
	case DKIOCGETBLOCKCOUNT:
		*(uint64_t *)data = parts[m].blocks * BLOCK / bsize[m];
		return 0;
	case DKIOCISWRITABLE:
		*(uint32_t *)data = 0;
		return 0;
	case DKIOCGETMAXBLOCKCOUNTREAD:
		*(uint64_t *)data = BUF_SIZE / bsize[m];
		return 0;
	default:
		return ENOTTY;
	}
}

static int
ice_psize(dev_t dev)
{
	return minor_ok(dev) ? (int)bsize[minor(dev)] : -1;
}

/* a read of /dev/riceufs0[sN]: a bufferful at a time into memory of ours, out with uiomove (never the reader's
 * address in this kernel: PAN); nothing held while the reader's memory is touched */
static int
ice_cread(dev_t dev, struct uio *uio, __unused int ioflag)
{
	uint32_t m = (uint32_t)minor(dev);
	uint64_t size;
	uint8_t *bounce;
	uint32_t chunk = nat_mq_chunk();        /* UP-ufsmq: BUF_SIZE unless iceufs_mq=N is on */
	int error = 0;

	if (!minor_ok(dev)) {
		return ENXIO;
	}
	if (uio_offset(uio) < 0) {
		return EINVAL;
	}
	size = parts[m].blocks * BLOCK;
	bounce = kalloc_data(chunk, Z_WAITOK);
	if (bounce == NULL) {
		return ENOMEM;
	}
	while (error == 0 && uio_resid(uio) > 0 && (uint64_t)uio_offset(uio) < size) {
		uint64_t at = (uint64_t)uio_offset(uio), want = LESSER_U64(uio_resid(uio), chunk);

		want = LESSER_U64(want, size - at);
		error = dev_read(m, at, bounce, want);
		if (error == 0) {
			error = uiomove((caddr_t)bounce, (int)want, uio);
		}
	}
	kfree_data(bounce, chunk);
	return error;
}

static int
ice_cwrite(__unused dev_t dev, __unused struct uio *uio, __unused int ioflag)
{
	n_write_refused++;
	return EROFS;                   /* never: not a byte of the reader's goes anywhere */
}

static const struct bdevsw ice_bdevsw = {
	.d_open     = ice_open,
	.d_close    = ice_close,
	.d_strategy = ice_strategy,
	.d_ioctl    = ice_ioctl,
	.d_dump     = eno_dump,
	.d_psize    = ice_psize,
	.d_type     = D_DISK,
};

static const struct cdevsw ice_cdevsw = {
	.d_open       = ice_open,
	.d_close      = ice_close,
	.d_read       = ice_cread,
	.d_write      = ice_cwrite,
	.d_ioctl      = ice_ioctl,
	.d_stop       = eno_stop,
	.d_reset      = eno_reset,
	.d_ttys       = NULL,
	.d_select     = eno_select,
	.d_mmap       = eno_mmap,
	.d_strategy   = eno_strat,
	.d_reserved_1 = eno_getc,
	.d_reserved_2 = eno_putc,
	.d_type       = D_DISK,
};

/* the GPT of LUN 0 into parts[]: header at block 1, both CRCs checked; names only are logged (not when quiet) */
static bool
gpt_read(bool quiet)
{
	uint8_t h[512];
	uint32_t hsize, count, esize, hcrc, tcrc, got, used = 0;
	uint64_t entries_lba, tbytes;
	const char *problem;
	bool ok = false;

	lck_mtx_lock(&iceufs_mtx);
	problem = read_blocks(1, 1);
	if (problem != NULL) {
		say("GPT: block 1: %s\n", problem);
		goto out;
	}
	memcpy(h, (const void *)buffer, sizeof(h));
	memcpy(gpt_head[0], h, sizeof(gpt_head[0]));
	hsize = le32(h + 12);
	if (memcmp(h, "EFI PART", 8) != 0 || hsize < 92 || hsize > sizeof(h) || le64(h + 24) != 1) {
		say("GPT: no header at block 1\n");
		goto out;
	}
	hcrc = le32(h + 16);
	h[16] = h[17] = h[18] = h[19] = 0;
	got = crc32(0, h, hsize);
	entries_lba = le64(h + 72);
	count = le32(h + 80);
	esize = le32(h + 84);
	tcrc = le32(h + 88);
	tbytes = (uint64_t)count * esize;
	if (got != hcrc) {
		say("GPT: header CRC %#x, the header says %#x: not used\n", got, hcrc);
		goto out;
	}
	if (esize < 128 || esize > 1024 || (esize & 7) || count == 0 || tbytes > BUF_SIZE || entries_lba < 2) {
		say("GPT: %u entries of %u bytes at block %llu: not a table this driver reads\n", count, esize, entries_lba);
		goto out;
	}
	problem = read_blocks(entries_lba, (uint32_t)((tbytes + BLOCK - 1) / BLOCK));
	if (problem != NULL) {
		say("GPT: the table: %s\n", problem);
		goto out;
	}
	got = crc32(0, (const void *)buffer, (size_t)tbytes);
	if (got != tcrc) {
		say("GPT: table CRC %#x, the header says %#x: not used\n", got, tcrc);
		goto out;
	}
	for (uint32_t i = 0; i < count && i < MAX_PARTS; i++) {
		const uint8_t *e = (const uint8_t *)buffer + (size_t)i * esize;
		uint64_t first = le64(e + 32), last = le64(e + 40);
		struct part *p = &parts[i + 1];
		bool empty = true;

		for (int b = 0; b < 16; b++) {
			empty &= e[b] == 0;
		}
		if (empty) {
			continue;
		}
		if (first > last || last >= lun_blocks) {
			say("GPT: entry %u lies outside the unit: left out\n", i + 1);
			continue;
		}
		for (int j = 0; j < 36; j++) {
			uint16_t ch = (uint16_t)(e[56 + 2 * j] | e[57 + 2 * j] << 8);

			if (ch == 0) {
				break;
			}
			p->name[j] = ch >= 0x20 && ch < 0x7f ? (char)ch : '?';
		}
		p->first = first;
		p->blocks = last - first + 1;
		memcpy(p->guid, e + 16, sizeof(p->guid));
		used++;
	}
	used_parts = used;
	if (!quiet) {
		say("GPT: header and table CRCs ok, %u of %u entries used%s\n", used, count,
		    count > MAX_PARTS ? " (only the first 128 looked at)" : "");
	}
	ok = true;
out:
	lck_mtx_unlock(&iceufs_mtx);
	if (ok && !quiet) {
		for (uint32_t i = 1; i <= MAX_PARTS; i++) {
			if (parts[i].blocks != 0) {
				say("  s%-3u %-24s first %10llu  %8llu blocks (%llu MB)\n", i, parts[i].name, parts[i].first,
				    parts[i].blocks, parts[i].blocks * BLOCK >> 20);
			}
		}
	}
	return ok;
}

static bool
devices_up(void)
{
	char name[64];
	uint32_t made = 0;

	parts[0].first = 0;
	parts[0].blocks = lun_blocks;
	strlcpy(parts[0].name, "LUN 0", sizeof(parts[0].name));
	for (uint32_t i = 0; i <= MAX_PARTS; i++) {
		bsize[i] = BLOCK;
	}
	bmajor = bdevsw_add(-1, &ice_bdevsw);
	cmajor = bmajor < 0 ? -1 : cdevsw_add_with_bdev(-1, &ice_cdevsw, bmajor);
	if (cmajor < 0) {
		say("no device numbers to be had\n");
		return false;
	}
	dev_ready = true;
	for (uint32_t i = 0; i <= MAX_PARTS; i++) {
		if (parts[i].blocks == 0) {
			continue;
		}
		if (i == 0) {
			snprintf(name, sizeof(name), "%s0", pfx);
		} else {
			snprintf(name, sizeof(name), "%s0s%u", pfx, i);
		}
		if (devfs_make_node(makedev(bmajor, i), DEVFS_BLOCK, UID_ROOT, GID_OPERATOR, 0640, "%s", name) == NULL) {
			say("no node %s (the name taken?)\n", name);
			continue;
		}
		(void)devfs_make_node(makedev(cmajor, i), DEVFS_CHAR, UID_ROOT, GID_OPERATOR, 0640, "r%s", name);
		made++;
	}
	say("device: /dev/%s0 (LUN 0, %llu blocks of %u) and %u partitions /dev/%s0sN, character /dev/r%s0[sN]; "
	    "majors %d/%d; READ ONLY\n", pfx, lun_blocks, BLOCK, made ? made - 1 : 0, pfx, pfx, bmajor, cmajor);
	return made != 0;
}

/* one read through a node, the way a program's read() goes: devfs, specfs, this driver's cdevsw/bdevsw */
static int
node_read(const char *path, off_t at, uint8_t *dst, int len)
{
	vfs_context_t ctx = vfs_context_kernel();
	vnode_t vp = NULLVP;
	int error, resid = 0;

	error = vnode_open(path, FREAD, 0, 0, &vp, ctx);
	if (error != 0) {
		return error;
	}
	error = vn_rdwr(UIO_READ, vp, (caddr_t)dst, len, at, UIO_SYSSPACE, 0, vfs_context_ucred(ctx), &resid,
	    vfs_context_proc(ctx));
	if (error == 0 && resid != 0) {
		error = EIO;
	}
	(void)vnode_close(vp, FREAD, ctx);
	return error;
}

/* an open for writing: must be refused; never succeeds without being closed again at once */
static int
node_open_write(const char *path)
{
	vfs_context_t ctx = vfs_context_kernel();
	vnode_t vp = NULLVP;
	int error;

	error = vnode_open(path, FREAD | FWRITE, 0, 0, &vp, ctx);
	if (error == 0) {
		(void)vnode_close(vp, FREAD | FWRITE, ctx);
	}
	return error;
}

/* a write(2) on a node opened for reading: the character device's d_write, which must refuse */
static int
node_write_on_read_open(const char *path, uint8_t *src, int len)
{
	vfs_context_t ctx = vfs_context_kernel();
	vnode_t vp = NULLVP;
	int error, resid = 0;

	error = vnode_open(path, FREAD, 0, 0, &vp, ctx);
	if (error != 0) {
		return -error;
	}
	error = vn_rdwr(UIO_WRITE, vp, (caddr_t)src, len, 0, UIO_SYSSPACE, 0, vfs_context_ucred(ctx), &resid,
	    vfs_context_proc(ctx));
	(void)vnode_close(vp, FREAD, ctx);
	return error;
}

static void
self_test(void)
{
	char want[37] = "userdata", cpath[64], bpath[64], wpath[64];
	uint8_t *a, *b, *c;
	uint32_t m = 0, fails = 0;
	int e1, e2, e3, e4, e5, e6;
	uint64_t refused_before = n_refused, rung_before;

	PE_parse_boot_argn("iceufs_part", want, sizeof(want));
	for (uint32_t i = 1; i <= MAX_PARTS && m == 0; i++) {
		if (parts[i].blocks != 0 && strcmp(parts[i].name, want) == 0) {
			m = i;
		}
	}
	for (uint32_t i = 1; i <= MAX_PARTS && m == 0; i++) {
		if (parts[i].blocks != 0) {
			m = i;
		}
	}
	if (m == 0) {
		say("SELF-TEST FAIL: no partition to read\n");
		return;
	}
	a = kalloc_data(BLOCK, Z_WAITOK | Z_ZERO);
	b = kalloc_data(BLOCK, Z_WAITOK | Z_ZERO);
	c = kalloc_data(BLOCK, Z_WAITOK | Z_ZERO);
	if (a == NULL || b == NULL || c == NULL) {
		say("self-test: no memory\n");
		goto done;
	}
	snprintf(cpath, sizeof(cpath), "/dev/r%s0s%u", pfx, m);
	snprintf(bpath, sizeof(bpath), "/dev/%s0s%u", pfx, m);
	snprintf(wpath, sizeof(wpath), "/dev/r%s0", pfx);
	rung_before = n_rung;

	/* 1-3: the first block of the partition, directly and through both nodes */
	e1 = dev_read(m, 0, a, BLOCK);
	e2 = node_read(cpath, 0, b, BLOCK);
	e3 = node_read(bpath, 0, c, BLOCK);
	say("self-test: s%u \"%s\" first block: direct %s (fnv %#llx, %s)\n", m, parts[m].name, e1 ? "FAILED" : "ok",
	    fnv(a, BLOCK), a[0] == 0 && memcmp(a, a + 1, BLOCK - 1) == 0 ? "all zero" : "data");
	say("self-test: %s (character): %s\n", cpath, e2 ? "read FAILED" :
	    memcmp(a, b, BLOCK) == 0 ? "ok, the same bytes" : "DIFFERENT bytes");
	say("self-test: %s (block, buffer cache): %s\n", bpath, e3 ? "read FAILED" :
	    memcmp(a, c, BLOCK) == 0 ? "ok, the same bytes" : "DIFFERENT bytes");
	if (e1 || e2 || e3 || memcmp(a, b, BLOCK) != 0 || memcmp(a, c, BLOCK) != 0) {
		say("  (errors %d / %d / %d)\n", e1, e2, e3);
		fails++;
	}
	/* 4: the whole unit's node: the GPT header at byte 4096 */
	e4 = node_read(wpath, BLOCK, b, BLOCK);
	say("self-test: %s at %u: %s\n", wpath, BLOCK, e4 ? "read FAILED" :
	    memcmp(b, "EFI PART", 8) == 0 ? "\"EFI PART\", ok" : "no GPT header (!)");
	if (e4 || memcmp(b, "EFI PART", 8) != 0) {
		fails++;
	}
	/* (information only: a btrfs superblock at 64 KB, as Fedora's userdata has) */
	if (parts[m].blocks * BLOCK > 0x11000 && node_read(cpath, 0x10000, b, BLOCK) == 0) {
		say("self-test: s%u at 64 KB: btrfs superblock magic %s\n", m,
		    memcmp(b + 0x40, "_BHRfS_M", 8) == 0 ? "found" : "not there");
	}
	/* 5-7: writes, all of which must be refused before anything reaches the controller */
	bzero(c, BLOCK);
	e5 = node_open_write(cpath);
	e6 = node_open_write(bpath);
	say("self-test: open %s for writing: %s (%d)\n", cpath, e5 ? "refused" : "ALLOWED (!)", e5);
	say("self-test: open %s for writing: %s (%d)\n", bpath, e6 ? "refused" : "ALLOWED (!)", e6);
	if (e5 == 0 || e6 == 0) {
		fails++;
	}
	e5 = node_write_on_read_open(cpath, c, BLOCK);
	say("self-test: write of one block on %s: %s (%d)\n", cpath, e5 == EROFS ? "refused, EROFS" :
	    e5 == 0 ? "ACCEPTED (!)" : e5 < 0 ? "NOT TRIED (open failed)" : "refused otherwise", e5);
	if (e5 <= 0) {
		fails++;
	}
	say("self-test: %llu commands rung for it, every one a whitelisted read; the whitelist refused %llu more "
	    "(%llu since boot: the WRITE(10) probe); %llu writes refused at the device\n", n_rung - rung_before,
	    n_refused - refused_before, n_refused - n_wtest_refused, n_write_refused);
	if (n_refused - n_wtest_refused != 1) {   /* (S8-5's write self-test refusals are its own) */
		fails++;
	}
done:
	say("SELF-TEST %s: %u problem%s; %llu bytes read from the unit since boot, %llu device reads\n",
	    fails == 0 && a != NULL && b != NULL && c != NULL ? "PASS" : "FAIL", fails, fails == 1 ? "" : "s",
	    n_read_bytes, n_dev_reads);
	if (a != NULL) {
		kfree_data(a, BLOCK);
	}
	if (b != NULL) {
		kfree_data(b, BLOCK);
	}
	if (c != NULL) {
		kfree_data(c, BLOCK);
	}
}

/* ---- icevar: one image file on Fedora's btrfs ------------------------------------------------------------------- */

static uint32_t icevar_mode;            /* boot-arg icevar=1|2 (0: nothing of this) */

static int
hexval(char c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

static void
hex32(char out[65], const uint8_t d[32])
{
	static const char x[] = "0123456789abcdef";

	for (int i = 0; i < 32; i++) {
		out[2 * i] = x[d[i] >> 4];
		out[2 * i + 1] = x[d[i] & 15];
	}
	out[64] = 0;
}

/* icevar_at=<decimal partition block> icevar_tag=<32 hex> [icevar_part=NAME]; all-zero placeholders = not armed */
static bool
var_args(uint64_t *at, uint8_t tag[16], char part[40])
{
	char s[24] = "", t[40] = "";
	bool nonzero = false;

	*at = 0;
	if (!PE_parse_boot_arg_str("icevar_at", s, sizeof(s)) || !PE_parse_boot_arg_str("icevar_tag", t, sizeof(t)) ||
	    s[0] == 0 || strlen(t) != 32) {
		return false;
	}
	for (const char *p = s; *p; p++) {
		if (*p < '0' || *p > '9' || *at > (1ULL << 40)) {
			return false;
		}
		*at = *at * 10 + (uint64_t)(*p - '0');
	}
	for (int i = 0; i < 16; i++) {
		int h = hexval(t[2 * i]), l = hexval(t[2 * i + 1]);

		if (h < 0 || l < 0) {
			return false;
		}
		tag[i] = (uint8_t)(h << 4 | l);
		nonzero |= tag[i] != 0;
	}
	strlcpy(part, "fedora", 40);
	(void)PE_parse_boot_arg_str("icevar_part", part, 40);
	return *at != 0 && nonzero;
}

/*
 * the partition's first MiB, and the btrfs device's first MiB and superblock copies (64 KiB, 64 MiB, 256 GiB, counted
 * from the btrfs device's first block fs_first: 0 for a btrfs on the partition itself, the dm-linear offset for header
 * version 2): never a data extent's. The caller has checked pb >= fs_first.
 */
static bool
var_forbidden(uint64_t pb, uint64_t n, uint64_t fs_first)
{
	static const uint64_t sb[3] = { 16, 16384, 67108864 };
	uint64_t d = pb - fs_first;

	if (pb < 256 || d < 256) {
		return true;
	}
	for (int i = 0; i < 3; i++) {
		if (sb[i] >= d && sb[i] < d + n) {
			return true;
		}
	}
	return false;
}

/* the header (a copy, 4 KB) checked against the boot-args and the GPT entry m; fills var or says why not */
static const char *
var_accept(const uint8_t *h, uint64_t at, const uint8_t tag[16], const char *want, uint32_t m)
{
	uint32_t n = le32(h + 20), version = le32(h + 16);
	uint64_t file_blocks = le64(h + 48), w_first = le64(h + 56), w_blocks = le64(h + 64), next = 0;
	uint64_t fs_first = 0, fs_blocks = parts[m].blocks;
	char name[41];

	if (memcmp(h, VAR_MAGIC, 16) != 0) {
		return "no image header at that block (magic)";
	}
	if (crc32(0, h, BLOCK - 4) != le32(h + BLOCK - 4)) {
		return "the header's CRC is wrong";
	}
	if (version != 1 && version != 2) {
		return "header version is not 1 or 2";
	}
	if (version == 2) {
		/* the btrfs sits on Fedora's dm-linear target: partition blocks fs_first .. fs_first + fs_blocks - 1 */
		fs_first = le64(h + 160);
		fs_blocks = le64(h + 168);
		if (fs_first < 256 || fs_blocks < 256 || fs_blocks > parts[m].blocks || fs_first > parts[m].blocks - fs_blocks) {
			return "the btrfs device's range (dm-linear) is not inside the partition";
		}
		for (int i = 176; i < VAR_EXT_AT; i++) {
			if (h[i] != 0) {
				return "the header's reserved bytes are not zero";
			}
		}
	}
	if (le64(h + 24) != at) {
		return "the header names another block as its own (a stale copy?)";
	}
	if (memcmp(h + 72, tag, 16) != 0) {
		return "the header's tag is not the boot-arg's (a header of another arm)";
	}
	memcpy(name, h + 120, 40);
	name[40] = 0;
	if (strcmp(name, want) != 0 || strcmp(name, parts[m].name) != 0) {
		return "the header's partition is not the one asked for";
	}
	if (le64(h + 32) != parts[m].first || le64(h + 40) != parts[m].blocks) {
		return "the header's partition place / size is not the GPT's";
	}
	if (n == 0 || n > VAR_MAX_EXT) {
		return "extent count out of range";
	}
	if (file_blocks < 16 || w_first < 1 || w_blocks == 0 || w_blocks > file_blocks || w_first > file_blocks - w_blocks) {
		return "file size or write window out of range (the window never holds the header)";
	}
	for (uint32_t i = 0; i < n; i++) {
		const uint8_t *e = h + VAR_EXT_AT + 24 * i;
		uint64_t fb = le64(e), pb = le64(e + 8), nb = le64(e + 16);

		if (fb != next || nb == 0 || nb > parts[m].blocks || pb > parts[m].blocks - nb) {
			return "an extent is out of order, empty or outside the partition";
		}
		if (pb < fs_first || nb > fs_blocks || pb - fs_first > fs_blocks - nb) {
			return "an extent is outside the btrfs device's range";
		}
		if (var_forbidden(pb, nb, fs_first)) {
			return "an extent covers the partition's first MiB or a btrfs superblock copy";
		}
		for (uint32_t j = 0; j < i; j++) {
			if (pb < var.ext[j].part_block + var.ext[j].blocks && var.ext[j].part_block < pb + nb) {
				return "two extents overlap";
			}
		}
		if (i == 0 && pb != at) {
			return "the file's first block is not the header's block";
		}
		var.ext[i] = (struct var_ext){ .file_block = fb, .part_block = pb, .blocks = nb };
		next += nb;
	}
	if (next != file_blocks) {
		return "the extents do not add up to the file";
	}
	var.n = n;
	var.lun_first = parts[m].first;
	var.part_blocks = parts[m].blocks;
	var.fs_first = fs_first;
	var.fs_blocks = fs_blocks;
	var.version = version;
	var.self = at;
	var.file_blocks = file_blocks;
	var.w_first = w_first;
	var.w_blocks = w_blocks;
	memcpy(var.tag, tag, 16);
	memcpy(var.sha, h + 88, 32);
	strlcpy(var.part, name, sizeof(var.part));
	return NULL;
}

/* the LUN block of file block fb (UINT64_MAX: none) */
static uint64_t
var_lba(uint64_t fb)
{
	for (uint32_t i = 0; i < var.n; i++) {
		if (fb >= var.ext[i].file_block && fb < var.ext[i].file_block + var.ext[i].blocks) {
			return var.lun_first + var.ext[i].part_block + (fb - var.ext[i].file_block);
		}
	}
	return UINT64_MAX;
}

/* one file block into dst (fua: from the medium) */
static const char *
var_read1(uint64_t fb, uint8_t *dst, bool fua)
{
	uint64_t lba = var_lba(fb);
	const char *problem;

	if (lba == UINT64_MAX) {
		return "no such file block";
	}
	lck_mtx_lock(&iceufs_mtx);
	problem = read_blocks_fua(lba, 1, fua);
	if (problem == NULL) {
		memcpy(dst, (const void *)buffer, BLOCK);
	}
	lck_mtx_unlock(&iceufs_mtx);
	return problem;
}

static void
var_pattern(uint8_t *p, uint64_t fb, uint64_t lba)
{
	memcpy(p, "ICELAND-VARTEST1", 16);
	memcpy(p + 16, var.tag, 16);
	for (int i = 0; i < 8; i++) {
		p[32 + i] = (uint8_t)(fb >> (8 * i));
		p[40 + i] = (uint8_t)(lba >> (8 * i));
	}
	bzero(p + 48, 16);
	for (uint32_t i = 64; i < BLOCK; i++) {
		p[i] = (uint8_t)((i * 131) ^ var.tag[i & 15]);
	}
}

/* a write that must be refused before the doorbell: true if it was */
static bool
var_must_refuse(const char *what, uint64_t lba, uint32_t blocks, int kind)
{
	const char *problem;
	uint64_t rung = n_rung;
	uint8_t cdb10[10] = { 0x2a, 0x08 }, response[64];
	struct cmd c;

	if (kind == 0 && blocks == 1 && var.budget != 0 && var_inside(lba, 1, true)) {
		say("icevar:   refusal test \"%s\": NOT TRIED (that block is inside the window)\n", what);
		return true;
	}
	lck_mtx_lock(&iceufs_mtx);
	if (kind == 1) {                /* WRITE(10) */
		put_be32(cdb10 + 2, (uint32_t)lba);
		cdb10[8] = (uint8_t)blocks;
		bzero(&c, sizeof(c));
		c.upiu[0] = 0x01;
		c.upiu[1] = 0x20;
		put_be32(c.upiu + 12, blocks * BLOCK);
		memcpy(c.upiu + 16, cdb10, 10);
		c.length = blocks * BLOCK;
		c.write = true;
		problem = run(&c, response);
	} else {
		problem = write_blocks_lun(lba, blocks, kind == 2 ? 1 : 0);
	}
	lck_mtx_unlock(&iceufs_mtx);
	if (problem != NULL && n_rung == rung) {
		say("icevar:   refusal test \"%s\" (LUN block %llu x %u): refused, nothing rung\n", what, lba, blocks);
		return true;
	}
	say("icevar:   refusal test \"%s\" (LUN block %llu x %u): NOT REFUSED (!) (%s)\n", what, lba, blocks,
	    problem ? problem : "written");
	return false;
}

static void
icevar_run(uint32_t mode)
{
	uint64_t at, t0, rung, reads_ok = 0;
	uint8_t tag[16], *h = NULL, *a = NULL, *b = NULL, *p = NULL, digest[32];
	char part[40], hex[65];
	const char *problem;
	uint32_t m = 0, fails = 0;
	SHA256_CTX ctx;

	if (!var_args(&at, tag, part)) {
		say("icevar: no icevar_at / icevar_tag from Fedora's arm step (or the payload's zero placeholders): "
		    "nothing done\n");
		return;
	}
	if (!gpt_read(false)) {
		say("icevar: FAIL: no GPT\n");
		return;
	}
	for (uint32_t i = 1; i <= MAX_PARTS && m == 0; i++) {
		if (parts[i].blocks != 0 && strcmp(parts[i].name, part) == 0) {
			m = i;
		}
	}
	if (m == 0) {
		say("icevar: FAIL: no partition \"%s\"\n", part);
		return;
	}
	h = kalloc_data(BLOCK, Z_WAITOK | Z_ZERO);
	a = kalloc_data(BLOCK, Z_WAITOK | Z_ZERO);
	b = kalloc_data(BLOCK, Z_WAITOK | Z_ZERO);
	p = kalloc_data(BLOCK, Z_WAITOK | Z_ZERO);
	if (h == NULL || a == NULL || b == NULL || p == NULL) {
		say("icevar: FAIL: no memory\n");
		goto out;
	}
	if (at >= parts[m].blocks) {
		say("icevar: FAIL: icevar_at %llu lies outside \"%s\"\n", at, part);
		goto out;
	}
	lck_mtx_lock(&iceufs_mtx);
	problem = read_blocks(parts[m].first + at, 1);
	if (problem == NULL) {
		memcpy(h, (const void *)buffer, BLOCK);
	}
	lck_mtx_unlock(&iceufs_mtx);
	if (problem != NULL) {
		say("icevar: FAIL: the header block: %s\n", problem);
		goto out;
	}
	problem = var_accept(h, at, tag, part, m);
	if (problem != NULL) {
		say("icevar: FAIL: header at %s block %llu NOT ACCEPTED: %s -- nothing more read, nothing written\n", part,
		    at, problem);
		goto out;
	}
	var.fence = true;               /* from here on: reads only inside the file */
	say("icevar: header ok: s%u \"%s\" (LUN first %llu, %llu blocks), file %llu blocks (%llu MB) in %u extents, "
	    "header at partition block %llu (LUN %llu), write window file blocks %llu..%llu (%llu blocks); mode %u (%s)\n",
	    m, var.part, var.lun_first, var.part_blocks, var.file_blocks, var.file_blocks * BLOCK >> 20, var.n, var.self,
	    var.lun_first + var.self, var.w_first, var.w_first + var.w_blocks - 1, var.w_blocks, mode,
	    mode == 2 ? "one test block may be written" : "read only");
	if (var.version == 2) {
		say("icevar:   header v2: btrfs device = dm-linear over partition blocks %llu..%llu (LUN %llu..%llu)\n",
		    var.fs_first, var.fs_first + var.fs_blocks - 1, var.lun_first + var.fs_first,
		    var.lun_first + var.fs_first + var.fs_blocks - 1);
	}
	for (uint32_t i = 0; i < var.n; i++) {
		const struct var_ext *e = &var.ext[i];

		say("icevar:   extent %u: file blocks %llu..%llu = partition blocks %llu..%llu = LUN %llu..%llu\n", i,
		    e->file_block, e->file_block + e->blocks - 1, e->part_block, e->part_block + e->blocks - 1,
		    var.lun_first + e->part_block, var.lun_first + e->part_block + e->blocks - 1);
	}
	for (uint64_t fb = var.w_first; fb < var.w_first + var.w_blocks; fb++) {
		uint64_t l = var_lba(fb), l0 = l;

		while (fb + 1 < var.w_first + var.w_blocks && var_lba(fb + 1) == l + 1) {
			fb++;
			l++;
		}
		say("icevar:   write window part: LUN %llu..%llu\n", l0, l);
	}

	/* every block of the file but the header, through the extents, hashed */
	SHA256_Init(&ctx);
	t0 = now_us();
	for (uint32_t i = 0; i < var.n && fails == 0; i++) {
		const struct var_ext *e = &var.ext[i];
		uint64_t off = e->file_block == 0 ? 1 : 0;

		while (off < e->blocks) {
			uint32_t nb = (uint32_t)LESSER_U64(e->blocks - off, BUF_BLOCKS);

			lck_mtx_lock(&iceufs_mtx);
			problem = read_blocks(var.lun_first + e->part_block + off, nb);
			if (problem == NULL) {
				SHA256_Update(&ctx, (const void *)buffer, (size_t)nb * BLOCK);
			}
			lck_mtx_unlock(&iceufs_mtx);
			if (problem != NULL) {
				say("icevar: read of extent %u at +%llu: %s\n", i, off, problem);
				fails++;
				break;
			}
			reads_ok += nb;
			off += nb;
		}
	}
	SHA256_Final(digest, &ctx);
	hex32(hex, digest);
	say("icevar: file blocks 1..%llu (%llu blocks) read in %llu ms: SHA-256 %s\n", var.file_blocks - 1, reads_ok,
	    (now_us() - t0) / 1000, hex);
	if (fails == 0 && memcmp(digest, var.sha, 32) == 0) {
		say("icevar: READ CHECK PASS: byte-identical with Fedora's file (the header's SHA-256)\n");
	} else {
		hex32(hex, var.sha);
		say("icevar: READ CHECK FAIL: the header says %s\n", hex);
		fails++;
	}

	/* the read fence: LUN block 0 and the block before the file's first extent */
	rung = n_rung;
	lck_mtx_lock(&iceufs_mtx);
	problem = read_blocks(0, 1);
	lck_mtx_unlock(&iceufs_mtx);
	say("icevar: read fence, LUN block 0: %s\n", problem ? problem : "READ (!)");
	fails += problem == NULL;
	if (!var_inside(var.lun_first + var.self - 1, 1, false)) {
		lck_mtx_lock(&iceufs_mtx);
		problem = read_blocks(var.lun_first + var.self - 1, 1);
		lck_mtx_unlock(&iceufs_mtx);
		say("icevar: read fence, the block before the header: %s\n", problem ? problem : "READ (!)");
		fails += problem == NULL;
	}
	fails += n_rung != rung;

	/* writes: in mode 1 even one inside the window is refused */
	if (mode < 2) {
		fails += !var_must_refuse("read-only mode: inside the window", var_lba(var.w_first), 1, 0);
		goto summary;
	}

	var.budget = 1;
	var.write_armed = true;
	{
		uint64_t w_lba = var_lba(var.w_first), last = var_lba(var.w_first + var.w_blocks - 1);
		uint64_t before = var.w_first - 1, after = var.w_first + 1;
		char hp[65];

		fails += !var_must_refuse("the header block", var_lba(0), 1, 0);
		fails += !var_must_refuse("the LUN block before the window", w_lba - 1, 1, 0);
		fails += !var_must_refuse("the LUN block after the window", last + 1, 1, 0);
		fails += !var_must_refuse("LUN 0 block 0", 0, 1, 0);
		fails += !var_must_refuse("two blocks (budget 1)", w_lba, 2, 0);
		fails += !var_must_refuse("WRITE(10) inside the window", w_lba, 1, 1);
		fails += !var_must_refuse("LUN 1 inside the window", w_lba, 1, 2);
		if (fails != 0) {
			say("icevar: a refusal test failed: no write test\n");
			goto summary;
		}
		/* before: the block, its neighbours, the header */
		problem = var_read1(var.w_first, a, true);
		say("icevar: write test block: file block %llu = LUN %llu; before: %s (fnv %#llx, %s)\n", var.w_first, w_lba,
		    problem ? problem : "read", fnv(a, BLOCK), a[0] == 0 && memcmp(a, a + 1, BLOCK - 1) == 0 ? "all zero" : "data");
		uint64_t f_before = 0, f_after = 0, f_head = fnv(h, BLOCK);

		if (problem == NULL && (problem = var_read1(before, b, true)) == NULL) {
			f_before = fnv(b, BLOCK);
			if (after < var.file_blocks && (problem = var_read1(after, b, true)) == NULL) {
				f_after = fnv(b, BLOCK);
			}
		}
		if (problem != NULL) {
			say("icevar: FAIL: a read before the write: %s\n", problem);
			fails++;
			goto summary;
		}
		var_pattern(p, var.w_first, w_lba);
		SHA256_Init(&ctx);
		SHA256_Update(&ctx, p, BLOCK);
		SHA256_Final(digest, &ctx);
		hex32(hp, digest);
		rung = n_rung;
		lck_mtx_lock(&iceufs_mtx);
		memcpy((void *)buffer, p, BLOCK);
		t0 = now_us();
		problem = write_blocks(w_lba, 1);
		say("icevar: WRITE(16) FUA of 1 block at LUN %llu: %s (%llu us; %llu rung)\n", w_lba, problem ? problem : "ok",
		    now_us() - t0, n_rung - rung);
		if (problem == NULL) {
			static const uint8_t sync10[10] = { 0x35 };
			uint8_t response[64];
			struct cmd c;

			make(&c, sync10, 10, 0);
			problem = run(&c, response);
			say("icevar: SYNCHRONIZE CACHE(10): %s\n", problem ? problem : "ok");
		}
		lck_mtx_unlock(&iceufs_mtx);
		if (problem != NULL) {
			fails++;
			goto summary;
		}
		bzero(b, BLOCK);
		problem = var_read1(var.w_first, b, true);
		say("icevar: read back (FUA): %s; pattern SHA-256 %s\n", problem ? problem :
		    memcmp(b, p, BLOCK) == 0 ? "IDENTICAL" : "DIFFERENT (!)", hp);
		fails += problem != NULL || memcmp(b, p, BLOCK) != 0;
		problem = var_read1(0, b, true);
		fails += problem != NULL || fnv(b, BLOCK) != f_head;
		say("icevar: header block after: %s\n", problem ? problem : fnv(b, BLOCK) == f_head ? "unchanged" : "CHANGED (!)");
		problem = var_read1(before, b, true);
		fails += problem != NULL || fnv(b, BLOCK) != f_before;
		say("icevar: file block %llu after: %s\n", before, problem ? problem :
		    fnv(b, BLOCK) == f_before ? "unchanged" : "CHANGED (!)");
		if (after < var.file_blocks) {
			problem = var_read1(after, b, true);
			fails += problem != NULL || fnv(b, BLOCK) != f_after;
			say("icevar: file block %llu after: %s\n", after, problem ? problem :
			    fnv(b, BLOCK) == f_after ? "unchanged" : "CHANGED (!)");
		}
		fails += !var_must_refuse("a second write (budget spent)", w_lba, 1, 0);
	}
summary:
	var.write_armed = false;
	var.budget = 0;
	say("icevar: %s %s: %u problem%s; %llu block%s written, %llu writes refused before the doorbell, %llu commands "
	    "rung since boot\n", mode == 2 ? "WRITE TEST" : "READ-ONLY TEST", fails == 0 ? "PASS" : "FAIL", fails,
	    fails == 1 ? "" : "s", var.n_written, var.n_written == 1 ? "" : "s", var.n_wrefused, n_rung);
out:
	if (h != NULL) {
		kfree_data(h, BLOCK);
	}
	if (a != NULL) {
		kfree_data(a, BLOCK);
	}
	if (b != NULL) {
		kfree_data(b, BLOCK);
	}
	if (p != NULL) {
		kfree_data(p, BLOCK);
	}
}

/*
 * ---- S8-5: the data and log windows (iceufs_write=1) ----------------------------------------------------------------
 * The owner's standing yes (MACOS-REPLACES-BLISSROM.md section 4, S8-5): the kernel writes LUN 0 blocks W_DATA..W_LOG-1
 * (45587712..61591039, userdata's inner GPT entry "data": the Data store, RamBlock's PersistOverlay window) and
 * W_LOG..W_END-1 (61591040..61853183, "log"; its last 8192 blocks are the SHLOG001 log window), 4096 bytes each, and
 * nothing else. The windows are compiled in; win_check() binds them to the disk, and win_start() arms them only with
 * iceufs_write=1 and every check passed. The checks, numbered as the "write: ON|off, check N" line gives the first that
 * failed (7: all passed):
 *   1 no icevar, and the unit (READ CAPACITY(16), 4096-byte blocks) holds the windows
 *   2 LUN 0's GPT: header and entry CRCs (gpt_read)
 *   3 exactly one entry "userdata": block 36683776, 25169659 blocks, unique GUID 00000000-0000-0000-0000-000000000000
 *     (W1-SHEET.md; the plan's section 6: the range check is bound to userdata's GUID)
 *   4 userdata's inner GPT (D-S8a, mk-userdata.py): "EFI PART", 92 bytes and their CRC, at inner block 1, 128 entries of
 *     128 bytes at inner block 2
 *   5 the inner entries' CRC
 *   6 exactly one "data" and one "log", and they are the two windows
 * The checks only read. Without iceufs_write=1 they run all the same (the Data store may then read the data window,
 * data-persist=1) and nothing is armed.
 *
 * Armed, ufs_permitted() lets through (win_permitted) only WRITE(10) / WRITE(16) to LUN 0, UPIU flag W only, direction
 * host to device, 1..128 blocks, length = blocks x 4096, the whole range inside ONE window; and SYNCHRONIZE CACHE(10)
 * with no data. Every other command that changes the medium (UNMAP, WRITE SAME, FORMAT UNIT, WRITE AND VERIFY, WRITE
 * BUFFER, MODE SELECT, ...) is refused armed or not, as is every WRITE while not armed; every refusal is logged
 * ("REFUSED: op LUN LBA, bytes": run(), hakios_iceland_ufs_win_write). Writes go through U-Boot's slot like reads,
 * polled, out of the same 512 KB buffer (the DMA path S8-2 and S8-4 proved; iceufs_ownlist stays off), as WRITE(10) with
 * FUA: pudding's command on SM8850 (UniXNU-pudding 1028ed6 scripts/pudding_ufs.c.txt:688-740) with sheng's forced unit
 * access for the Data store (ShengUfs 99d8bcd RootCommands.h:314-329, NativeUfs.cpp:1321-1334). A GPT header found
 * changed later (hakios_iceland_ufs_gpt_check: the log every 30 rounds, the Data store at its open) disarms both windows
 * for the rest of the boot.
 *
 * The self-test (win_selftest, every boot that reaches the unit, switch on or off): nine commands that must be refused
 * before the doorbell either way (WRITE(10) at the block before the data window, WRITE(16) at the block after the log
 * window, WRITE(10) of two blocks across the two windows, WRITE(10) at LUN 0 block 0 and at the inner GPT header,
 * WRITE(10) to LUN 1, UNMAP, WRITE SAME(16), FORMAT UNIT); then W_TEST, the log partition's first block (below the log
 * window): switch on, it is written (WRITE(10) FUA), synchronised, read back with FUA and compared; switch off, its
 * WRITE(10) is the tenth refusal. Line "wtest PASS|FAIL: R/T refused, N written, read back same|NOT same|-"; a FAIL
 * disarms.
 */
#define U_FIRST                 36683776ULL     /* userdata on LUN 0 (W1-SHEET.md) */
#define U_BLOCKS                25169659ULL
#define W_TEST                  W_LOG           /* the self-test's scratch block */
static const uint8_t userdata_guid[16] = {      /* 00000000-0000-0000-0000-000000000000 as a GPT entry holds it */
	0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00
};
static uint32_t win_checked;            /* win_check's answer (7: all passed) */
static uint64_t n_written;              /* blocks written in this boot */

/* a GPT entry's UTF-16LE name (at entry + 56) against an ASCII name */
static bool
name16(const uint8_t *e, const char *ascii)
{
	for (unsigned i = 0; i < 36; i++) {
		uint16_t ch = (uint16_t)(e[56 + 2 * i] | e[57 + 2 * i] << 8);

		if (ch != (uint8_t)ascii[i]) {
			return false;
		}
		if (ch == 0) {
			return true;
		}
	}
	return false;
}

/* the window checks (iceufs_mtx not held): the number of the first that failed, 7 when all passed */
static uint32_t
win_check(void)
{
	uint8_t *b;
	uint32_t m = 0, step = 4, seen[2] = { 0, 0 };
	uint64_t f[2] = { 0, 0 }, l[2] = { 0, 0 };
	const char *problem;

	if (icevar_mode != 0 || lun_blocks < W_END) {
		return 1;
	}
	if (!gpt_read(true)) {
		return 2;
	}
	for (uint32_t i = 1; i <= MAX_PARTS; i++) {
		if (parts[i].blocks != 0 && strcmp(parts[i].name, "userdata") == 0) {
			if (m != 0) {
				return 3;
			}
			m = i;
		}
	}
	if (m == 0 || parts[m].first != U_FIRST || parts[m].blocks != U_BLOCKS ||
	    memcmp(parts[m].guid, userdata_guid, sizeof(userdata_guid)) != 0) {
		return 3;
	}
	b = kalloc_data(5 * BLOCK, Z_WAITOK | Z_ZERO);
	if (b == NULL) {
		return 4;
	}
	lck_mtx_lock(&iceufs_mtx);
	problem = read_blocks(U_FIRST + 1, 5);          /* the inner header and its four entry blocks */
	if (problem == NULL) {
		memcpy(b, (const void *)buffer, 5 * BLOCK);
	}
	lck_mtx_unlock(&iceufs_mtx);
	if (problem == NULL && memcmp(b, "EFI PART", 8) == 0 && le32(b + 12) == 92 && le64(b + 24) == 1 &&
	    le64(b + 72) == 2 && le32(b + 80) == 128 && le32(b + 84) == 128) {
		uint32_t want = le32(b + 16);

		memcpy(gpt_head[1], b, sizeof(gpt_head[1]));
		b[16] = b[17] = b[18] = b[19] = 0;
		step = crc32(0, b, 92) != want ? 4 : crc32(0, b + BLOCK, 4 * BLOCK) != le32(b + 88) ? 5 : 6;
	}
	for (uint32_t i = 0; step == 6 && i < 128; i++) {
		const uint8_t *e = b + BLOCK + 128 * i;
		int k = name16(e, "data") ? 0 : name16(e, "log") ? 1 : -1;

		if (k >= 0) {
			seen[k]++;
			f[k] = U_FIRST + le64(e + 32);
			l[k] = U_FIRST + le64(e + 40) + 1;
		}
	}
	if (step == 6 && seen[0] == 1 && seen[1] == 1 && f[0] == W_DATA && l[0] == W_LOG && f[1] == W_LOG && l[1] == W_END) {
		step = 7;
	}
	kfree_data(b, 5 * BLOCK);
	return step;
}

/* a WRITE(10) (op 0x2a) or WRITE(16) (0x8a) with FUA of n blocks from the buffer, or another op with the W flag */
static void
win_cmd(struct cmd *c, uint8_t op, uint64_t lba, uint32_t n, uint8_t lun)
{
	bzero(c, sizeof(*c));
	c->upiu[0] = 0x01;                      /* COMMAND */
	c->upiu[1] = 0x20;                      /* W */
	c->upiu[2] = lun;
	put_be32(c->upiu + 12, n * BLOCK);
	c->upiu[16] = op;
	c->upiu[17] = 0x08;                     /* FUA */
	if (op == 0x2a) {
		put_be32(c->upiu + 18, (uint32_t)lba);
		c->upiu[23] = (uint8_t)(n >> 8);
		c->upiu[24] = (uint8_t)n;
	} else {
		for (int i = 0; i < 8; i++) {
			c->upiu[18 + i] = (uint8_t)(lba >> (56 - 8 * i));
		}
		put_be32(c->upiu + 26, n);
	}
	c->length = n * BLOCK;
	c->write = n != 0;
}

/* WRITE(10) of the buffer's first n blocks to LUN 0 [lba, lba + n), with FUA unless !fua (kit1: the store's cached
 * write); iceufs_mtx held. The whitelist judges it (win_permitted: the same windows and limits with or without FUA). */
static const char *
win_write_locked_fua(uint64_t lba, uint32_t n, bool fua)
{
	uint8_t response[64];
	struct cmd c;
	const char *problem;

	if (lba > 0xffffffffULL) {
		return "LBA";                   /* (WRITE(10)'s 32 bits; the windows are far below) */
	}
	win_cmd(&c, 0x2a, lba, n, 0);
	if (!fua) {
		c.upiu[17] = 0;                 /* kit1: WRITE(10) without FUA (sheng's cached write) */
	}
	problem = run(&c, response);
	if (problem == NULL) {
		n_written += n;
	}
	return problem;
}

/* WRITE(10) FUA of the buffer's first n blocks to LUN 0 [lba, lba + n); iceufs_mtx held. The whitelist judges it. */
static const char *
win_write_locked(uint64_t lba, uint32_t n)
{
	return win_write_locked_fua(lba, n, true);
}

/* SYNCHRONIZE CACHE(10), the whole unit; iceufs_mtx held */
static const char *
win_sync_locked(void)
{
	static const uint8_t sync10[10] = { 0x35 };
	uint8_t response[64];
	struct cmd c;

	make(&c, sync10, 10, 0);
	return run(&c, response);
}

/* one command that must be refused before the doorbell (iceufs_mtx held): 1 when it was */
static uint32_t
win_refused(uint8_t op, uint8_t lun, uint64_t lba, uint32_t n)
{
	uint8_t response[64];
	struct cmd c;
	uint64_t rung = n_rung, refused = n_refused;
	bool no = false;

	win_cmd(&c, op, lba, n, lun);
	no = run(&c, response) != NULL && n_rung == rung;
	n_wtest_refused += n_refused - refused;
	return no ? 1 : 0;
}

static void
win_selftest(void)
{
	uint8_t *p = kalloc_data(BLOCK, Z_WAITOK | Z_ZERO);
	uint32_t refused, total = 9;
	const char *readback = "-";
	bool armed = win_armed, pass;

	lck_mtx_lock(&iceufs_mtx);
	refused = win_refused(0x2a, 0, W_DATA - 1, 1) + win_refused(0x8a, 0, W_END, 1) + win_refused(0x2a, 0, W_LOG - 1, 2) +
	    win_refused(0x2a, 0, 0, 1) + win_refused(0x2a, 0, U_FIRST + 1, 1) + win_refused(0x2a, 1, W_TEST, 1) +
	    win_refused(0x42, 0, W_TEST, 1) + win_refused(0x93, 0, W_TEST, 1) + win_refused(0x04, 0, 0, 0);
	if (!armed) {
		total++;
		refused += win_refused(0x2a, 0, W_TEST, 1);
	} else if (p != NULL) {
		var_pattern(p, mach_absolute_time(), W_TEST);
		memcpy((void *)buffer, p, BLOCK);
		readback = win_write_locked(W_TEST, 1);
		if (readback == NULL) {
			readback = win_sync_locked();
		}
		if (readback == NULL) {
			bzero((void *)buffer, BLOCK);
			readback = read_blocks_fua(W_TEST, 1, true);
		}
		if (readback == NULL) {
			readback = memcmp((const void *)buffer, p, BLOCK) == 0 ? "same" : "NOT same";
		}
	}
	lck_mtx_unlock(&iceufs_mtx);
	pass = refused == total && (!armed || (p != NULL && strcmp(readback, "same") == 0));
	if (!pass) {
		win_armed = false;
	}
	say("wtest %s: %u/%u refused, %llu written, read back %s\n", pass ? "PASS" : "FAIL", refused, total, n_written,
	    readback);
	if (p != NULL) {
		kfree_data(p, BLOCK);
	}
}

/* LUN 0's and userdata's GPT headers against those win_check read (iceufs_mtx held): 0 the same; else disarmed */
static unsigned
gpt_check_locked(void)
{
	unsigned changed = win_checked == 7 ? 0 : 1;

	for (int i = 0; i < 2 && changed == 0; i++) {
		if (read_blocks(i == 0 ? 1 : U_FIRST + 1, 1) != NULL || memcmp((const void *)buffer, gpt_head[i], 92) != 0) {
			changed = 2 + (unsigned)i;
		}
	}
	if (changed > 1 && win_armed) {
		win_armed = false;
		say("write: off, GPT %u changed\n", changed);
	}
	return changed;
}

unsigned
hakios_iceland_ufs_gpt_check(void)
{
	unsigned changed;

	lck_mtx_lock(&iceufs_mtx);
	changed = gpt_check_locked();
	lck_mtx_unlock(&iceufs_mtx);
	return changed;
}

/* the data window for the Data store: 2 armed (read-write), 1 checked but not armed (read only), 0 neither */
int
hakios_iceland_ufs_win_data(uint64_t *first, uint64_t *blocks)
{
	*first = W_DATA;
	*blocks = W_LOG - W_DATA;
	return root_state != 1 || win_checked != 7 ? 0 : win_armed ? 2 : 1;
}

/* LUN 0 blocks [lba, lba + blocks) from src (kernel memory), inside one window, with FUA unless !fua: 0, EPERM, EIO */
static int
win_write_fua(uint64_t lba, uint32_t blocks, const void *src, bool fua)
{
	const uint8_t *in = src;
	const char *problem = NULL;

	if (!win_armed || in == NULL || !win_inside(lba, blocks)) {
		n_refusals++;
		say("REFUSED: op %#x LUN %#x LBA %llu, %u B\n", 0x2a, 0, lba, blocks * BLOCK);
		return EPERM;
	}
	if (nat_on) {
		/* iceufs_native=1: WRITE(10) (FUA unless !fua) of 512 KB per queued tag, each judged by the same whitelist */
		return nat_rw_fua(lba, blocks, (uint8_t *)(uintptr_t)in, true, NAT_QD_MOST, fua);
	}
	while (blocks > 0 && problem == NULL) {
		uint32_t n = LESSER_U32(blocks, BUF_BLOCKS);

		lck_mtx_lock(&iceufs_mtx);
		memcpy((void *)buffer, in, (size_t)n * BLOCK);
		problem = win_write_locked_fua(lba, n, fua);
		lck_mtx_unlock(&iceufs_mtx);
		if (problem != NULL && said_fail++ < 8) {
			say("write %llu: %s\n", lba, problem);
		}
		in += (size_t)n * BLOCK;
		lba += n;
		blocks -= n;
	}
	return problem == NULL ? 0 : EIO;
}

/* LUN 0 blocks [lba, lba + blocks) from src (kernel memory), inside one window, with FUA: 0, EPERM (refused), EIO */
int
hakios_iceland_ufs_win_write(uint64_t lba, uint32_t blocks, const void *src)
{
	return win_write_fua(lba, blocks, src, true);
}

/*
 * kit1 (25 Nov): the store's cached write, sheng's (ShengUfs 16b NativeUfs.cpp:1616-1627: the store window's write as
 * WRITE(10) without FUA, made durable by the store's own SYNCHRONIZE CACHE). The source-storage archive's NativeIcelandUfs
 * (k1-coll, RamBlock 737f6da's write back) calls it from native_ufs_store_write_cached and defines a weak default that is
 * the FUA window write above; this strong one takes its place at link. The same refusal checks (win_armed, win_inside:
 * the S8-5 windows only) and, per command, the same whitelist (win_permitted, which never asked for FUA). data-fua=1 on
 * the line (RamBlock's write-through switch) forces FUA here as well. A caller sees nothing durable until
 * hakios_iceland_ufs_win_sync(): RamBlock orders pages, sync, bitmap, sync.
 */
int hakios_iceland_ufs_win_write_cached(uint64_t lba, uint32_t blocks, const void *src);

int
hakios_iceland_ufs_win_write_cached(uint64_t lba, uint32_t blocks, const void *src)
{
	static int fua = -1;            /* data-fua, read once */

	if (fua < 0) {
		uint32_t v = 0;

		fua = PE_parse_boot_argn("data-fua", &v, sizeof(v)) && v != 0;
	}
	return win_write_fua(lba, blocks, src, fua != 0);
}

int
hakios_iceland_ufs_win_sync(void)
{
	const char *problem;

	bool barrier = nat_q31();       /* GAIN8 item 8: the flush barrier (iceufs_q31=1 with the native path) */

	if (!win_armed) {
		return EPERM;
	}
	if (barrier) {
		nat_barrier_enter();    /* every queued command started before this sync ends first; no new one starts */
	}
	lck_mtx_lock(&iceufs_mtx);
	problem = win_sync_locked();
	lck_mtx_unlock(&iceufs_mtx);
	if (barrier) {
		nat_barrier_leave(problem == NULL);
	}
	return problem == NULL ? 0 : EIO;
}

/*
 * stor-1: LUN 0's Block Limits VPD page (B0h), asked once (an INQUIRY: a read the whitelist has always allowed), for the
 * transfer limit the storage archive publishes (hakios_iceland_ufs_xfer_most) and for UNMAP (trim_probe). The fields are
 * SBC-4's: MAXIMUM TRANSFER LENGTH (bytes 8..11), OPTIMAL TRANSFER LENGTH (12..15), MAXIMUM UNMAP LBA COUNT (20..23),
 * MAXIMUM UNMAP BLOCK DESCRIPTOR COUNT (24..27), in the LU's 4096-byte blocks; 0 = the device names no limit. iceufs_mtx held.
 */
static struct {
	uint8_t asked, ok;
	uint32_t max_xfer, opt_xfer, unmap_lbas, unmap_descs;
} blim;

static void
limits_probe(void)
{
	static const uint8_t b0[6] = { 0x12, 1, 0xb0, 0, 64, 0 };
	const uint8_t *b = (const uint8_t *)buffer;
	uint8_t response[64];
	struct cmd c;

	LCK_MTX_ASSERT(&iceufs_mtx, LCK_MTX_ASSERT_OWNED);
	if (blim.asked) {
		return;
	}
	blim.asked = 1;
	bzero((void *)buffer, 64);
	make(&c, b0, 6, 64);
	if (run(&c, response) == NULL && b[1] == 0xb0 && ((uint32_t)b[2] << 8 | b[3]) >= 60) {
		blim.ok = 1;
		blim.max_xfer = be32(b + 8);
		blim.opt_xfer = be32(b + 12);
		blim.unmap_lbas = be32(b + 20);
		blim.unmap_descs = be32(b + 24);
	}
	say("stor: LUN 0 block limits (VPD B0h): %s; transfer most %u, optimal %u blocks; unmap %u blocks, %u descriptors\n",
	    blim.ok ? "ok" : "not given", blim.max_xfer, blim.opt_xfer, blim.unmap_lbas, blim.unmap_descs);
}

/*
 * stor-1, icestor_lim (the storage archive's RootWindows.cpp and RamBlock ice3 publish it as IOMaximumByteCountRead/Write):
 * the bytes one request may carry. The host's part is this controller's as the owner's Linux drives it (facts: linux
 * a2e1ea44d3c3 drivers/ufs/core/ufshcd.c:9774-9776, the UFS host template: max_sectors SZ_1M / SECTOR_SIZE = 1 MiB a
 * command, max_segment_size PRDT_DATA_BYTE_COUNT_MAX = 256 KiB (include/ufs/ufshci.h:473), sg_tablesize SG_ALL = 128, our
 * PRDT_MAX); the device's part is LUN 0's MAXIMUM TRANSFER LENGTH (VPD B0h) when it names one. 1 MiB is also one
 * iceufs_wave round: NAT_WAVE_TAGS commands of NAT_SEG. Before the unit is up (or on a host without it: QEMU) the host's
 * 1 MiB alone.
 */
#define STOR_XFER_HOST          (1024u * 1024u)
uint32_t hakios_iceland_ufs_xfer_most(void);

uint32_t
hakios_iceland_ufs_xfer_most(void)
{
	uint32_t most = STOR_XFER_HOST;

	if (root_state != 1) {
		return most;
	}
	lck_mtx_lock(&iceufs_mtx);
	limits_probe();
	if (blim.max_xfer != 0 && (uint64_t)blim.max_xfer * BLOCK < most) {
		most = blim.max_xfer * BLOCK;
	}
	lck_mtx_unlock(&iceufs_mtx);
	return most;
}

/* stor-1, iceufs_trim=1: does LUN 0 take UNMAP (see "UNMAP of the Data store's freed pages")? iceufs_mtx held; reads only */
static const char *
trim_probe(uint32_t *most)
{
	static const uint8_t cap16[16] = { 0x9e, 0x10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 32, 0, 0 };
	static const uint8_t b2[6] = { 0x12, 1, 0xb2, 0, 8, 0 };
	const uint8_t *b = (const uint8_t *)buffer;
	uint8_t response[64];
	struct cmd c;
	uint32_t max;

	bzero((void *)buffer, 64);
	make(&c, cap16, 16, 32);
	if (run(&c, response) != NULL || !(b[14] & 0x80)) {
		return "no LBPME";
	}
	limits_probe();
	if (!blim.ok || blim.unmap_lbas == 0 || blim.unmap_descs == 0) {
		return "no unmap limits (VPD B0h)";
	}
	max = blim.unmap_lbas;
	bzero((void *)buffer, 64);
	make(&c, b2, 6, 8);
	if (run(&c, response) == NULL && b[1] == 0xb2 && ((uint32_t)b[2] << 8 | b[3]) >= 4 && !(b[5] & 0x80)) {
		return "no LBPU (VPD B2h)";
	}
	*most = max < TRIM_MOST ? max : TRIM_MOST;
	return NULL;
}

/*
 * stor-1, iceufs_trim=1 (STORAGE WRITE; K4T: built in, iceufs_trim=0 on a line is off): the Data store names its page area, LUN 0 blocks
 * [first, first + blocks), once. 0 with the blocks per command in *most when UNMAP may be used there; else an errno and
 * nothing is ever unmapped. The area is kept only inside [W_DATA + 2, W_LOG).
 */
int
hakios_iceland_ufs_win_unmap_open(uint64_t first, uint64_t blocks, uint32_t *most)
{
	const char *problem = NULL;
	uint32_t want = 0, max = 0, skip_s = 0;

	*most = 0;
	if (!PE_parse_boot_argn("iceufs_trim", &want, sizeof(want)) || want != 1) {
		return ENOTSUP;         /* iceufs_trim=0 (or any value but 1) on the line: no command */
	}
	lck_mtx_lock(&iceufs_mtx);
	if (root_state != 1 || win_checked != 7 || !win_armed || !nat_on) {
		problem = "the windows are not armed on the native path";
	} else if (trim.lo != 0) {
		problem = "already open";
	} else if (blocks == 0 || first < W_DATA + 2 || first >= W_LOG || blocks > W_LOG - first) {
		problem = "the page area is not inside the data window";
	} else {
		problem = trim_probe(&max);
	}
	if (problem == NULL) {
		trim.max = max;
		trim.hi = first + blocks;
		trim.lo = first;
		*most = max;
	}
	lck_mtx_unlock(&iceufs_mtx);
	say("trim: %s%s; LUN 0 blocks %llu+%llu, %u a command\n", problem ? "off: " : "ON (iceufs_trim=1)", problem ? problem : "",
	    first, blocks, max);
	if (problem == NULL && PE_parse_boot_argn("iceufs_trimskip", &skip_s, sizeof(skip_s)) && skip_s != 0) {
		/*
		 * P123-91: the sweep macOS makes of all free space at every mount (13.6 M blocks in 48 K commands, 12 s) keeps the
		 * storage busy while the system starts. Skipping a clean-up never harms data: those blocks were cleaned at earlier
		 * starts and stay clean-able; space freed in these seconds is cleaned at a later full sweep. Every
		 * TRIM_FULL_EVERY-th boot by the log's own count keeps today's sweep, so free space is still cleaned now and then.
		 * Without the log's count (log window not open) nothing is skipped.
		 */
		if (log_boot_no != 0 && log_boot_no % TRIM_FULL_EVERY != 0) {
			uint64_t until;

			clock_interval_to_deadline(skip_s, NSEC_PER_SEC, &until);
			trim.skip_until = until;
			say("trim: requests in the first %u s are answered done and not sent (iceufs_trimskip=%u; boot %u, the whole sweep "
			    "every %uth)\n", skip_s, skip_s, log_boot_no, TRIM_FULL_EVERY);
		} else {
			say("trim: the whole sweep this boot (iceufs_trimskip=%u; boot %u)\n", skip_s, log_boot_no);
		}
	}
	return problem == NULL ? 0 : EPERM;
}

/* stor-1, iceufs_trim=1: UNMAP of LUN 0 blocks [lba, lba + blocks), inside the opened page area: 0, EPERM (refused), EIO */
int
hakios_iceland_ufs_win_unmap(uint64_t lba, uint64_t blocks)
{
	if (trim.lo == 0 || !win_armed || !nat_on || blocks == 0 || lba < trim.lo || lba >= trim.hi || blocks > trim.hi - lba) {
		n_refusals++;
		say("REFUSED: op %#x LUN %#x LBA %llu, %llu blocks\n", 0x42, 0, lba, blocks);
		return EPERM;
	}
	uint64_t until = trim.skip_until;

	if (until != 0) {
		/* P123-91 (iceufs_trimskip; the range above passed the same checks): answered done, nothing sent; 0 = success, as an error could make macOS stop cleaning for good */
		if (mach_absolute_time() < until) {
			__atomic_fetch_add(&trim.n_skipped, 1, __ATOMIC_RELAXED);
			__atomic_fetch_add(&trim.n_skipped_blocks, blocks, __ATOMIC_RELAXED);
			if (!__atomic_exchange_n(&trim.said_skip, true, __ATOMIC_RELAXED)) {
				say("trim: the first request skipped: LUN 0 blocks %llu+%llu\n", lba, blocks);
			}
			return 0;
		}
		if (__atomic_compare_exchange_n(&trim.skip_until, &until, 0, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
			say("trim: skipping ends: %llu requests, %llu blocks (%llu MiB) not sent; the clean-up goes on from here\n",
			    trim.n_skipped, trim.n_skipped_blocks, trim.n_skipped_blocks * BLOCK >> 20);
		}
	}
	while (blocks > 0) {
		uint32_t n = (uint32_t)LESSER_U64(blocks, trim.max);
		uint8_t response[64];
		const char *problem;
		struct cmd c;

		lck_mtx_lock(&iceufs_mtx);
		trim_cmd(&c, (uint8_t *)buffer, lba, n);
		trim.now = true;
		problem = run(&c, response);
		trim.now = false;
		lck_mtx_unlock(&iceufs_mtx);
		if (problem != NULL) {
			if (trim.n_failed++ < 4) {
				say("unmap %llu+%u: %s\n", lba, n, problem);
			}
			return EIO;
		}
		lba += n;
		blocks -= n;
	}
	return 0;
}

/*
 * ---- S8-5: the log window (SHLOG001 version 5, sheng's layout) ------------------------------------------------------
 * The log partition's last 8192 blocks (L_WIN = 61844992..61853183; mk-userdata.py wrote the header at W1) in sheng's
 * BootLog.c layout, version 5 (prior art UniXNU-sheng c5ffb46 package/BootLog.c:1-14 and 380-399): block 0 the header,
 * blocks 1..32 the message area, blocks 33.. slots of 16 blocks in a ring (509 of them). Here:
 *   - the message area is version 5's stream ring (msg_mode 1): every byte of the kernel's message buffer, appended
 *     across boots; msg_head (lo, hi) bytes in all, the newest min(msg_head, 128 KiB) ending at msg_head mod 128 KiB;
 *   - each slot holds the next piece of that stream: 64 bytes "#slot S boot B t=Ts n=N crc=C" (space padded, a newline
 *     last), the N bytes (C their CRC-32) and a NUL; slots_written counts them across boots, so the ring keeps the last
 *     509 pieces (32 MiB) of every boot it saw;
 *   - the header goes on from the one on the medium when that is ours (this window, this layout): slots_written and
 *     msg_head continue, the tag names the boot ("iceland-xnu boot B", W1's empty header being boot 0), and boot_id,
 *     uptime_s, rounds and write_errors are this boot's; anything else is started anew.
 * A round, every 2 s when the message buffer grew, in pudding's order (UniXNU-pudding 1028ed6 scripts/pudding_ufs.c.txt:
 * 852-962): the new slots, the message area's changed blocks, SYNCHRONIZE CACHE, then the header that names them,
 * SYNCHRONIZE CACHE. Power lost before the header is on the medium leaves the old one, which names only what was there
 * before the round: a slot torn mid-write fails its CRC, and the message ring may lose its oldest bytes, never show
 * unnamed ones. The header is one 4096-byte block written with FUA (the unit's own atomic write of a logical block).
 * A round never waits for the unit: it try-locks iceufs_mtx and comes back 2 s later when a read holds it (pudding's
 * try-locks, :964-978). Three failed rounds in a row stop it (state 3); a changed GPT header (every 30 rounds) stops it
 * with nothing more written and disarms the windows (state 4, in memory only).
 * At loader return (hakios_iceland_ufs_close: panic, halt or reset-after) a last round, only when the lock is free, no
 * command is in the slot, the controller is enabled with the list running and slot 0 idle (pudding's panic flush,
 * :980-1020), and not in an interrupt; its header has state 5. The lock is kept: no command starts after it.
 */
#define L_WIN                   61844992ULL     /* the log window: the log partition's last 8192 blocks */
#define L_BLOCKS                8192u
#define L_RING                  (32 * BLOCK)    /* the message area */
#define L_SLOT_TEXT             (16 * BLOCK - 64 - 1)
#define L_TAG                   "iceland-xnu boot %u"
struct shlog {                  /* BootLog.c struct boot_log_header, version 5 */
	char magic[8];
	uint32_t version, header_bytes;
	uint64_t boot_id, first_lba;
	uint32_t window_blocks, msg_first, msg_blocks, msg_bytes, slot_first, slot_blocks, slot_count, slots_written;
	uint32_t uptime_s, rounds, write_errors, gpt_open, gpt_last, state;
	char tag[32];
	uint32_t export_first, export_blocks, export_bytes, export_generation, export_below, diag_first, diag_bytes;
	uint32_t msg_mode, msg_resyncs, msg_head_lo, msg_head_hi;
};
_Static_assert(sizeof(struct shlog) == 168, "SHLOG001 version 5");
static struct {
	struct shlog h;
	uint8_t *ring;                  /* the message area as on the medium */
	uint64_t head, t0;              /* msg_head; this boot's start */
	char *bufc;                     /* the kernel's message buffer as last seen */
	int size, x;                    /* ... its size, and the next byte to take */
	uint32_t whole;                 /* bytes still to take from its oldest (a first look, or after it was replaced) */
	volatile bool open;
	char pan[216];                  /* P123-109: a panic's first line, taken after the message buffer's bytes (psci_halt.c) */
	volatile uint32_t pan_n, pan_x;
} lg;

/*
 * kit1 (25 Nov): the previous boot's log, read-only, as sysctl kern.unixnu_prev_log (UniXNU-sheng 28ae25a "keep the
 * previous run's UFS log for kern.unixnu_prev_log": package/BootLog.c:2804-2856 prev_log_copy, BootDiagExport.c:25-37;
 * BSD-2-Clause-Patent; runs/k1/sheng/SHENG-K1.md section 5). Before this boot's first round, when the header on the medium
 * describes this very window (SHLOG001, version >= 3, our first block, size, message and slot geometry, slots written),
 * one buffer gets sheng's SHPREV01 copy of it: a 4096-byte prefix (magic, version 1, the extent count, the window's
 * blocks, then each extent's first block and count), then the extents' blocks in order: the header and message area
 * (blocks 0..32), the newest iceprevlog (default 64, sheng's PrevSlots; at most 64) slots, and the 15 blocks after the
 * slot ring (sheng's startup checkpoints; unused here). scripts/read-sheng-log.py --prev decodes it. Reads only, all
 * inside the log window, with the window's own reads (read_blocks_fua under iceufs_mtx): NO write is added. Our ring
 * continues across boots, so the newest slots before this boot's first round are the previous boot's last ones.
 * The buffer (about 4.2 MiB with 64 slots) is kmem, made at this point and kept for the boot; only its pointer and size
 * are globals. iceprevlog=0 on a line: no copy, no memory (the sysctl answers ENOENT, as when nothing was kept).
 */
#define PREV_SLOTS_MOST         64u
#define PREV_PREFIX             4096u
struct prev_prefix {
	char magic[8];
	uint32_t version, extents, window_blocks, reserved;
	uint32_t extent[PREV_SLOTS_MOST + 2][2];
};
_Static_assert(sizeof(struct prev_prefix) <= PREV_PREFIX, "the prefix fits its block");
static uint8_t *volatile prev_log;
static uint32_t prev_log_bytes;

static int
prev_log_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	const uint8_t *blob = __atomic_load_n(&prev_log, __ATOMIC_ACQUIRE);

	if (blob == NULL) {
		return ENOENT;
	}
	return SYSCTL_OUT(req, blob, prev_log_bytes);
}
SYSCTL_PROC(_kern, OID_AUTO, unixnu_prev_log, CTLTYPE_OPAQUE | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, prev_log_sysctl, "S",
    "the previous boot's UFS log window (SHPREV01; read-sheng-log.py --prev)");

/* iceufs_mtx held; `buffer` holds the window's blocks 0..32 as lg_open read them from the medium */
static void
prev_copy(void)
{
	const struct shlog *o = (const struct shlog *)buffer;
	const uint32_t slot_count = (L_BLOCKS - 33) / 16, tail = 33 + slot_count * 16;
	uint32_t want = PREV_SLOTS_MOST, keep, n = 0, total = 0;
	struct prev_prefix p;
	vm_offset_t out = 0;
	vm_size_t size;
	uint8_t *at;
	const char *problem = NULL;

	(void)PE_parse_boot_argn("iceprevlog", &want, sizeof(want));
	if (want == 0) {
		say("log: previous boot's copy off (iceprevlog=0)\n");
		return;
	}
	want = want > PREV_SLOTS_MOST ? PREV_SLOTS_MOST : want;
	if (memcmp(o->magic, "SHLOG001", 8) != 0 || o->version < 3 || o->first_lba != L_WIN || o->window_blocks != L_BLOCKS ||
	    o->msg_first != 1 || o->msg_blocks != 32 || o->slot_first != 33 || o->slot_blocks != 16 ||
	    o->slot_count != slot_count || o->slots_written == 0) {
		say("log: no previous boot's log in the window (kern.unixnu_prev_log: ENOENT)\n");
		return;
	}
	bzero(&p, sizeof(p));
	memcpy(p.magic, "SHPREV01", 8);
	p.version = 1;
	p.window_blocks = L_BLOCKS;
	p.extent[n][0] = 0;
	p.extent[n][1] = 33;            /* the header and the message area */
	total += 33;
	n++;
	keep = o->slots_written < want ? o->slots_written : want;
	keep = keep > slot_count ? slot_count : keep;
	for (uint32_t i = o->slots_written - keep; i != o->slots_written; i++) {
		p.extent[n][0] = 33 + (i % slot_count) * 16;
		p.extent[n][1] = 16;
		total += 16;
		n++;
	}
	if (tail < L_BLOCKS) {
		p.extent[n][0] = tail;
		p.extent[n][1] = L_BLOCKS - tail;
		total += L_BLOCKS - tail;
		n++;
	}
	p.extents = n;
	size = PREV_PREFIX + (vm_size_t)total * BLOCK;
	if (kmem_alloc(kernel_map, &out, round_page(size), KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) !=
	    KERN_SUCCESS) {
		say("log: previous boot's copy: no memory (%llu B)\n", (uint64_t)size);
		return;
	}
	memcpy((void *)out, &p, sizeof(p));
	at = (uint8_t *)out + PREV_PREFIX;
	memcpy(at, (const void *)buffer, (size_t)33 * BLOCK);
	at += (size_t)33 * BLOCK;
	for (uint32_t e = 1; e < n && problem == NULL; e++) {
		problem = read_blocks_fua(L_WIN + p.extent[e][0], p.extent[e][1], true);
		if (problem == NULL) {
			memcpy(at, (const void *)buffer, (size_t)p.extent[e][1] * BLOCK);
			at += (size_t)p.extent[e][1] * BLOCK;
		}
	}
	if (problem != NULL) {
		kmem_free(kernel_map, out, round_page(size));
		say("log: previous boot's copy: a read failed (%s): none kept\n", problem);
		return;
	}
	prev_log_bytes = (uint32_t)size;
	__atomic_store_n(&prev_log, (uint8_t *)out, __ATOMIC_RELEASE);
	say("log: the previous boot's log kept for kern.unixnu_prev_log (%u B: header, messages, %u slots, tail)\n",
	    prev_log_bytes, keep);
}

/* the log window's header and message area read (iceufs_mtx held); true when the log may run */
static bool
lg_open(void)
{
	struct shlog *h = &lg.h;
	uint32_t boot = 0;
	bool ours;

	lg.ring = kalloc_data(L_RING, Z_WAITOK | Z_ZERO);
	if (lg.ring == NULL || read_blocks_fua(L_WIN, 33, true) != NULL) {
		return false;
	}
	memcpy(h, (const void *)buffer, sizeof(*h));
	ours = memcmp(h->magic, "SHLOG001", 8) == 0 && h->version == 5 && h->header_bytes == sizeof(*h) &&
	    h->first_lba == L_WIN && h->window_blocks == L_BLOCKS && h->msg_first == 1 && h->msg_blocks == 32 &&
	    h->slot_first == 33 && h->slot_blocks == 16 && h->slot_count == (L_BLOCKS - 33) / 16 && h->msg_mode == 1;
	if (ours) {
		memcpy(lg.ring, (const void *)(buffer + BLOCK), L_RING);
		lg.head = (uint64_t)h->msg_head_hi << 32 | h->msg_head_lo;
		if (strncmp(h->tag, L_TAG, 17) == 0) {
			for (const char *s = h->tag + 17; s < h->tag + 31 && *s >= '0' && *s <= '9'; s++) {
				boot = boot * 10 + (uint32_t)(*s - '0');
			}
		}
	} else {
		bzero(h, sizeof(*h));
		memcpy(h->magic, "SHLOG001", 8);
		h->version = 5;
		h->header_bytes = sizeof(*h);
		h->first_lba = L_WIN;
		h->window_blocks = L_BLOCKS;
		h->msg_first = 1;
		h->msg_blocks = 32;
		h->slot_first = 33;
		h->slot_blocks = 16;
		h->slot_count = (L_BLOCKS - 33) / 16;
		h->msg_mode = 1;
		lg.head = 0;
	}
	bzero(h->tag, sizeof(h->tag));
	snprintf(h->tag, sizeof(h->tag), L_TAG, boot + 1);
	h->boot_id = mach_absolute_time();
	h->uptime_s = h->rounds = h->write_errors = h->gpt_open = h->gpt_last = 0;
	h->state = 2;
	/* kit1: the previous boot's copy, before this boot's first round; `buffer` still holds blocks 0..32 as read above */
	prev_copy();
	lg.t0 = h->boot_id;
	log_boot_no = boot + 1;
	lg.open = true;
	say("log: SHLOG001 at %llu, boot %u, %u slots, %llu B before%s\n", L_WIN, boot + 1, h->slots_written, lg.head,
	    ours ? "" : " (new)");
	return true;
}

/* up to max new bytes of the kernel's message buffer into dst, NULs left out; how many */
static uint32_t
lg_take_msgbuf(uint8_t *dst, uint32_t max)
{
	struct msgbuf *mb = msgbufp;
	uint32_t got = 0, avail;

	if (mb == NULL || !bsd_log_lock(oslog_is_safe())) {
		return 0;
	}
	if (mb->msg_bufc != lg.bufc || mb->msg_size != lg.size) {
		/* the first look, or the kernel's buffer replaced (log_setsize): all of it, oldest first */
		lg.h.msg_resyncs += lg.bufc != NULL;
		lg.bufc = mb->msg_bufc;
		lg.size = mb->msg_size;
		lg.x = mb->msg_bufx;
		lg.whole = (uint32_t)mb->msg_size;
	}
	if (lg.size <= 0 || lg.x < 0 || lg.x >= lg.size || mb->msg_bufx < 0 || mb->msg_bufx >= lg.size) {
		bsd_log_unlock();
		return 0;
	}
	avail = lg.whole != 0 ? lg.whole : (uint32_t)((mb->msg_bufx - lg.x + lg.size) % lg.size);
	while (avail != 0 && got < max) {
		char ch = lg.bufc[lg.x];

		lg.x = lg.x + 1 < lg.size ? lg.x + 1 : 0;
		avail--;
		lg.whole -= lg.whole != 0;
		if (ch != 0) {
			dst[got++] = (uint8_t)ch;
		}
	}
	bsd_log_unlock();
	return got;
}

/*
 * The message buffer's new bytes, then the panic's line (P123-109): once the panic has begun the kernel stops writing to its
 * message buffer (printf's log_putc), so psci_panic_reset_wait hands the panic line over by hakios_iceland_ufs_close_panic.
 */
static uint32_t
lg_take(uint8_t *dst, uint32_t max)
{
	uint32_t got = lg_take_msgbuf(dst, max);

	while (got < max && lg.pan_x < lg.pan_n) {
		dst[got++] = (uint8_t)lg.pan[lg.pan_x++];
	}
	return got;
}

/* one round (iceufs_mtx held): NULL when done or when there was nothing new; after a failure the header on the medium
 * names nothing of it, and the next round takes the same bytes again */
static const char *
lg_round(bool last)
{
	struct shlog *h = &lg.h, keep = lg.h;
	uint64_t head0 = lg.head, t;
	char *bufc0 = lg.bufc;
	int size0 = lg.size, x0 = lg.x;
	uint32_t whole0 = lg.whole, slots = 0, n;
	const char *problem = NULL;
	uint8_t *b = (uint8_t *)buffer;

	while (problem == NULL && slots < 16 && (n = lg_take(b + 64, L_SLOT_TEXT)) != 0) {
		char line[65];
		uint32_t blocks = (64 + n + 1 + BLOCK - 1) / BLOCK;
		int len;

		absolutetime_to_nanoseconds(mach_absolute_time() - lg.t0, &t);
		len = snprintf(line, sizeof(line), "#slot %u boot %s t=%llus n=%u crc=%08x", h->slots_written, h->tag + 17,
		    t / NSEC_PER_SEC, n, crc32(0, b + 64, n));
		for (int i = len < 0 ? 0 : len; i < 63; i++) {
			line[i] = ' ';
		}
		line[63] = '\n';
		memcpy(b, line, 64);
		b[64 + n] = 0;
		bzero(b + 64 + n + 1, blocks * BLOCK - (64 + n + 1));
		problem = win_write_locked(L_WIN + 33 + (uint64_t)(h->slots_written % h->slot_count) * 16, blocks);
		if (problem == NULL) {
			for (uint32_t i = 0; i < n; i++) {
				lg.ring[(lg.head + i) % L_RING] = b[64 + i];
			}
			lg.head += n;
			h->slots_written++;
			slots++;
		}
	}
	if (problem == NULL && slots == 0 && !last) {
		return NULL;
	}
	if (problem == NULL && lg.head != head0) {
		/* the message area's changed blocks, from the first changed one (all 32 when it went round) */
		uint64_t d = lg.head - head0;
		uint32_t first = d >= L_RING ? 0 : (uint32_t)(head0 % L_RING / BLOCK);
		uint32_t count = (uint32_t)LESSER_U64((head0 % BLOCK + d + BLOCK - 1) / BLOCK, 32);

		while (problem == NULL && count > 0) {
			uint32_t k = LESSER_U32(count, 32 - first);

			memcpy(b, lg.ring + (size_t)first * BLOCK, (size_t)k * BLOCK);
			problem = win_write_locked(L_WIN + 1 + first, k);
			first = 0;
			count -= k;
		}
	}
	if (problem == NULL) {
		problem = win_sync_locked();
	}
	if (problem == NULL && (h->rounds + 1) % 30 == 0 && gpt_check_locked() != 0) {
		h->state = 4;
		problem = "GPT";
	}
	if (problem == NULL) {
		absolutetime_to_nanoseconds(mach_absolute_time() - lg.t0, &t);
		h->uptime_s = (uint32_t)(t / NSEC_PER_SEC);
		h->rounds++;
		h->msg_head_lo = (uint32_t)lg.head;
		h->msg_head_hi = (uint32_t)(lg.head >> 32);
		h->msg_bytes = (uint32_t)LESSER_U64(lg.head, L_RING);
		h->state = last ? 5 : 2;
		bzero(b, BLOCK);
		memcpy(b, h, sizeof(*h));
		problem = win_write_locked(L_WIN, 1);
		if (problem == NULL) {
			problem = win_sync_locked();
		}
	}
	if (problem != NULL) {
		uint32_t errors = keep.write_errors + 1, state = h->state;

		*h = keep;
		h->write_errors = errors;
		h->state = state == 4 ? 4 : 2;
		lg.head = head0;
		lg.bufc = bufc0;
		lg.size = size0;
		lg.x = x0;
		lg.whole = whole0;
	}
	return problem;
}

static void
lg_thread(__unused void *arg, __unused wait_result_t wr)
{
	uint32_t failed = 0;

	while (lg.open && !closing) {
		if (lck_mtx_try_lock(&iceufs_mtx)) {
			const char *problem = lg_round(false);

			lck_mtx_unlock(&iceufs_mtx);
			failed = problem == NULL ? 0 : failed + 1;
			if (problem != NULL && (failed == 3 || lg.h.state != 2)) {
				lg.h.state = lg.h.state == 2 ? 3 : lg.h.state;
				lg.open = false;
				say("log: stopped (%s), state %u\n", problem, lg.h.state);
			}
		}
		delay_for_interval(2000, NSEC_PER_MSEC);
	}
}

/* iceufs_mtx not held: the checks, the switch, the self-test, the log */
static void
win_start(void)
{
	uint32_t mode = 0;
	thread_t thread;
	bool ok;

	PE_parse_boot_argn("iceufs_write", &mode, sizeof(mode));
	win_checked = win_check();
	win_armed = mode == 1 && win_checked == 7;
	say("write: %s, check %u (data %llu..%llu, log %llu..%llu)\n", win_armed ? "ON" : "off", win_checked, W_DATA,
	    W_LOG - 1, W_LOG, W_END - 1);
	win_selftest();
	if (!win_armed) {
		return;
	}
	lck_mtx_lock(&iceufs_mtx);
	ok = lg_open();
	lck_mtx_unlock(&iceufs_mtx);
	if (ok && kernel_thread_start(lg_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}

/*
 * ---- the native path (iceufs_native=1; lane B, 23 Nov 2026) --------------------------------------------------------
 * The iPadOS UFS bench's own list, interrupt, queue, recovery and auto-hibern8 (w152-w156 of 2 Nov 2026, stage-tested S3,
 * S4, S5, S7 and S9 on this tablet under iPadOS 26.6.2: 3.4 GB/s) as this kernel's storage path, OFF BY DEFAULT. Without
 * iceufs_native=1 none of it runs (nat_start returns at its first line): no memory, no register, no line, and every
 * command goes through U-Boot's borrowed slot 0 as above. With iceufs_native=1 (stage 2 or more, the unit up, no
 * icevar, not with iceufs_ownlist=1), after win_start and before the root may read:
 *   S3  the list base moves to a list of ours (UTRLRSR 0, UTRLBA/UTRLBAU ours, UTRLRSR 1; U-Boot's back at the close, the
 *       same way): 32 descriptors, then 32 command descriptors of 4 KB, contiguous. Tag 0 is run()'s: every command
 *       made one at a time (the log, SYNCHRONIZE CACHE, the GPT checks, /dev reads, iceufs_sha) goes there, under
 *       iceufs_mtx as before; nothing is read from or written to U-Boot's memory any more.
 *   S5  tags 1..8 carry the root's reads (READ(16), 1 MB each) and the windows' writes
 *       (WRITE(10) FUA, 512 KB each, built by win_cmd), up to qd at a time, through bounce buffers of ours.
 *   S4  on the Pad's controller only (never with iceufs_hc), iceufs_irq=1 (default): completions by GIC SPI 265 through
 *       the kernel's GIC driver (gic_v3_spi_attach); the handler clears IS.UTRCS (and auto-hibern8's two bits while
 *       AHIT is ours), nothing else: any other IS bit masks the line and polling takes over. iceufs_irq=0: polled.
 *   S7  a command not done in 2 s: its slot cleared (UTRLCLR, write 0 to its bit); a read is rung again (twice at most)
 *       after a cleared timeout, the controller's error or a transient sense key (nat_judge); a write never is; a slot
 *       UTRLCLR cannot clear stops everything (`dead`, as today).
 *   S9  with the interrupt in use and the host able (CAP bit 23), iceufs_ah8=1 (default): auto-hibern8, AHIT 10 ms
 *       (156ub's value); U-Boot's AHIT back at the close.
 * EVERY command on every tag is judged by the same whitelist (ufs_permitted), as it sits in its command descriptor, before
 * its doorbell bit is rung (nat_prepare): the same reads, the same two windows, the same arming, the same refusals.
 * The self-test (nat_selftest) runs before the root may read; any failure hands the list back and the path stays U-Boot's
 * slot 0. iceufs_native=2: the same, and a read-only bench after it (test only: it delays the root by some seconds).
 * S1, the iPadOS bench's ml_io_unmap panic: that bench mapped the GIC distributor with ml_io_map, which makes a PERMANENT
 * kernel map entry (osfmk/arm/io_map.c: KMA_PERMANENT unless `unmappable`), and gave it back with ml_io_unmap ->
 * kmem_free -> vm_map_delete: "Attempting to remove permanent VM map entry" (osfmk/vm/vm_map.c), the panic ipad17h met in
 * the ADSP driver (hakios_iceland_adsp.c mic_map). Here nothing is mapped for the interrupt: the GIC is the kernel's
 * (gic_v3_irq.c), the line's count comes from gic_v3_spi_count, and no mapping is made that is ever given back.
 */
extern kern_return_t gic_v3_spi_attach(uint32_t intid, bool edge, void (*handler)(void *context, uint32_t intid),
    void *context);
extern void gic_v3_spi_mask(uint32_t intid);
extern void gic_v3_spi_unmask(uint32_t intid);    /* S2: the line back after a recovery */
/* S2 fatal IS bits: UE plus DFES/UTPES/HCFES/SBFES group (lenzhang TransferPoll.h mask 0x71880, facts) */
#define IS_FATAL_RST    (IS_UE | 0x71880u)
extern void gic_v3_spi_detach(uint32_t intid);
extern uint64_t gic_v3_spi_count(uint32_t intid);
extern int get_preemption_level(void);
extern boolean_t ml_get_interrupts_enabled(void);
extern vm_offset_t ml_io_map_unmappable(vm_offset_t phys_addr, vm_size_t size, uint32_t flags);   /* kit1: iceufs_wclist */
extern void ml_io_unmap(vm_offset_t addr, vm_size_t sz);
static void close_say(const char *line);

#define REG_UTRLCLR             0x5c
#define GIC_UFS_INTID           (32u + 265u)    /* kaanapali.dtsi ufs_mem_hc: interrupts = <GIC_SPI 265 LEVEL_HIGH> */
#define NAT_UCD_SIZE            4096u
#define NAT_LIST_BYTES          (4096u + NAT_SLOTS * NAT_UCD_SIZE)
#define NAT_RCHUNK              256u            /* blocks: 1 MB per queued READ(16) (the bench's DIRECT_MAX) */
#define NAT_WCHUNK              BUF_BLOCKS      /* 512 KB per queued WRITE(10): win_permitted's own limit */
#define NAT_AHIT                (10u | 3u << 10)        /* 10 x 1 ms (156ub's AHIT_BENCH) */
/*
 * PWR EL-P4 (30 Nov 2026), iceufs_ah8=2: auto-hibern8 as 1, and the Qualcomm vendor register UFS_AH8_CFG (0xfc) |= 0x3c,
 * the hardware clock-request enables of sys / ICE core / UniPro core / aux clocks (bits 2..5), so those clocks drop their
 * votes while the link sits in auto-hibern8. Read back and logged; the value as found is put back wherever AHIT is
 * (nat_ah8_off, nat_close). Facts: Linux ufs-qcom.h UFS_AH8_CFG 0xFC / UFS_HW_CLK_CTRL_EN, set after link startup when
 * auto-hibern8 is supported (ufs-qcom.c ufs_qcom_link_startup_post_change); elden drivers/ufs/NativeUfs.cpp:1566-1577
 * (BSD-2-Clause, Thxsry/unixnu-elden e46c7d4), the same value. Sheng: none (ShengUfs sets no auto-hibern8).
 */
#define REG_AH8_CFG             0xfc
#define AH8_CLK_REQ             0x3cu
#define NAT_TEST_BLOCKS         1024u           /* the self-test's 4 MB from block 0 */
#define NAT_UTRD(t)             (nat->utrd + 32 * (t))   /* kit1: through the descriptors' view (iceufs_wclist) */
#define NAT_UCD(t)              (nat->va + 4096 + NAT_UCD_SIZE * (t))
#define NAT_UCD_PA(t)           (nat->pa + 4096 + NAT_UCD_SIZE * (t))

struct nat {
	vm_offset_t va;                 /* our list: 32 descriptors, then 32 command descriptors */
	uint64_t pa;
	vm_size_t size;
	vm_offset_t bounce[NAT_SLOTS];  /* tags 1..qd: NAT_RCHUNK blocks each */
	uint32_t uboot_lo, uboot_hi;    /* U-Boot's list base, as read before the switch */
	uint32_t qd, busy, most;        /* depth; the tags taken (nat_mtx); most taken at once */
	volatile uint32_t in_flight;    /* tags taken (for the close) */
	bool irq_attached, ah8_on, ah8_cfg_on;
	volatile bool irq_use, irq_masked;
	uint32_t ah8_saved, ah8_is_before, other_is, ah8_cfg;   /* ah8_cfg: UFS_AH8_CFG as found (PWR, iceufs_ah8=2) */
	volatile uint64_t n_irq, n_irq_done, n_h8_enter, n_h8_exit;
	uint64_t n_cmds, n_rd, n_wr, n_retries, n_cleared, n_clear_failed, n_timeouts, n_sleeps;
	/* kit1 (sheng's extras, see "the native path's kit1 extras" below) */
	vm_offset_t utrd;               /* the descriptors as this driver writes and reads them: wc, or va */
	vm_offset_t wc;                 /* iceufs_wclist=1: a write-combined view of the list's first page; 0: none */
	uint32_t spin_us, zc, fifo;     /* iceufs_spin_us, iceufs_zc, iceufs_fifo */
	uint32_t tk_next, tk_serve;     /* iceufs_fifo: the takers' tickets (nat_mtx) */
	uint64_t n_spun, n_zc, n_bounced, n_fifo_waits;
	/* stor-1 (see "the native path's transfer shape" below) */
	uint32_t wave, aspin, wkeep;    /* iceufs_wave, iceufs_aspin, iceufs_wkeep */
	uint32_t qos;                   /* PERF1 item 8: iceufs_qos (the block above nat_qos_hold) */
	uint64_t n_qos;                 /* its hold spells */
	uint32_t tmo_rd, tmo_wr;        /* iceufs_tmo: a queued read's and a write's deadline, us */
	uint64_t n_wave, n_nospin;
	/* GAIN8 item 8, iceufs_q31 (the block above nat_barrier_enter) */
	uint32_t q31, barrier;          /* the word; syncs waiting for or holding the queue (nat_mtx) */
	uint64_t n_barriers, wsince;    /* flush barriers so far; blocks written through the queue since the last sync */
	/* S2 (iceufs_reset): host-reset recovery state, all heap (no new statics) */
	uint32_t rst_on;                        /* iceufs_reset=1 */
	volatile uint32_t rst_want, rst_running, rst_epoch, fatal_is, wr_flight;
	uint32_t ahit_saved;                    /* AHIT as found, for the recovery's restore when AH8 off */
	uint64_t n_rst, n_rst_fail;
	struct ufsrst_snap snap;                /* vendor + UniPro snapshot taken in nat_start */
	/* UP-ufsmq (iceufs_mq=N, iceufs_mqw=1; "The queue depth word" below): heap, all zero without the word */
	uint32_t mq_want, mq_w, mq_cap;         /* the word's N; iceufs_mqw; CAP as read */
	uint32_t mq_n;                          /* tags one wave request keeps in flight; 0 = off (once 0 never set again) */
	uint32_t mq_why;                        /* why it went to 0: MQ_WHY_* */
	uint32_t mq_max;                        /* most tags in one round */
	uint64_t mq_cnt[2][4];                  /* [read|write][requests, commands, zero-copy commands, bytes] */
	uint64_t mq_rounds, mq_flight;          /* rounds rung and the tags in them (average in flight = flight / rounds) */
	uint64_t mq_fb[4];                      /* requests that went the old way: MQ_FB_* */
	uint64_t mq_err, mq_last_us, mq_last_bytes[2];
};
/*
 * The native path's transfer shape (stor-1, 6 Dec 2026). Method: UniXNU-caihong 881a079 "v110" and e529d5d "v111"
 * (breezecz, BSD-2-Clause-Patent; drivers/ufs: a request cut into 256 KiB commands sent as a wave over free slots, a
 * per-request share of the slots, longer command deadlines, a spin that gives way when the queue is busy). The values are
 * this host's and this driver's, not caihong's: 256 KiB is NAT_SEG, one UFSHCI PRDT entry (an 18-bit byte count); the
 * queue is tags 1..8 of the 32 slots (nat_start's qd). All of it lives in nat_*, so none acts without iceufs_native; each
 * has a word whose 0 is the behaviour before, and icestor=0 is 0 for all of them (a word of its own on the line wins).
 * The whitelist is untouched: every command is still judged in its slot before its doorbell. THIS PATH CARRIES THE
 * WINDOWS' WRITES TOO (the Data store's and the log's WRITE(10), inside W_DATA..W_END-1 as before): a STORAGE WRITE path.
 *   iceufs_wave=1   a request of more than 64 blocks through the queue goes as commands of 64 blocks (256 KiB, NAT_WAVE)
 *                   rung together, at most NAT_WAVE_TAGS (4, half the queue) per request and round, so a second request
 *                   finds tags. 0: READ(16) of 1 MiB, WRITE(10) of 512 KiB, up to 8 at once, as before. Callers that
 *                   ask for depth 1 (the self-test's single commands, the bench's QD1 rows) are not cut.
 *   iceufs_tmo=1    a queued read waits 10 s for its doorbell bit (tried 3 times: 30 s), a write (queued, or tag 0's:
 *                   WRITE, SYNCHRONIZE CACHE, UNMAP) 30 s, then UTRLCLR as before. 30 s is the SCSI disk command timeout
 *                   this unit runs under in the owner's Linux (sd.h SD_TIMEOUT 30 * HZ; a fact, no text taken); caihong's
 *                   15 s / 10 s are its own unit's. Before: 2 s for everything, and a write that took longer was an EIO
 *                   the Data store never recovers from in that boot. Once the run is closing the wait is 2 s again (the
 *                   close waits 3 s for the queue). 0: 2 s.
 *   iceufs_aspin=1  with more than NAT_WAVE_TAGS tags in flight a waiter sleeps on the interrupt at once instead of
 *                   spinning iceufs_spin_us first (completions then arrive faster than the spin pays for; caihong's
 *                   adaptive spin, our threshold: not measured on the tablet). 0: always the spin.
 *   iceufs_wkeep=1  (ShengUfs c1ec2b5 "keep the data of a write in the cache after the command", rponeawa,
 *                   BSD-2-Clause-Patent: RootCommands.h hostAwait invalidates only data the device wrote) a write's data
 *                   are cleaned to memory before the doorbell (dc cvac) and no longer invalidated (dc civac): the device
 *                   does not change them, so the caller's pages (zero copy) or the bounce buffer stay in the cache.
 *                   Reads are invalidated before and after as before. 0: clean + invalidate, as before.
 */
#define NAT_WAVE                (NAT_SEG / BLOCK)
#define NAT_WAVE_TAGS           4u
/*
 * The native path's kit1 extras (25 Nov; ShengUfs main f020bd6 / refs shengufs 16b: README.md:34-62, NativeUfs.cpp:1000-1205,
 * CompletionWait.h; runs/k1/sheng/SHENG-K1.md section 9). All of them live in nat_*, so none acts without iceufs_native;
 * each has a word whose 0 is lane B's behaviour, and the default is sheng's. The whitelist is untouched: every command is
 * still judged in its slot before its doorbell, writes only inside the S8-5 windows (W_DATA..W_END-1).
 *   iceufs_spin_us=200  (sheng native-ufs-spin-us, native-ufs-wait=1) with the interrupt in use, a waiter first spins up to
 *                       200 us with one WFE per poll (the event stream and nat_irq's SEV end each WFE) before it sleeps on
 *                       the interrupt: a command takes about 100 us, a woken thread 30-37 us to run (sheng's figures). The
 *                       waiter runs preemptible with interrupts on, so a pending preemption is taken at once (sheng ends
 *                       the spin early for one). Polled (no interrupt): unchanged.
 *   iceufs_wclist=1     (sheng native_ufs_list_mode 1, hostContiguous(4096, kIOMapWriteCombineCache)) the 32-byte
 *                       descriptors are written and read through a write-combined view of the list's first page
 *                       (ml_io_map_unmappable(VM_WIMG_WCOMB) of the same physical page), not through the cached one: two
 *                       descriptors share a 64-byte line, and on a non-coherent stream cleaning one tag's line wrote back a
 *                       stale copy of its neighbour's (the OCS the controller had just written). The command descriptors
 *                       (4 KB each) stay cached and cleaned as before. No view: the cached one, as before.
 *   iceufs_zc=1         (sheng: zero-copy through a PRDT of up to 64 entries / 1 MiB per command when the pages are
 *                       reachable) a command's data go straight to or from the caller's kernel memory when it starts on a
 *                       64-byte line and every page has a physical address within NAT_PRDT_MOST entries (nat_reachable);
 *                       otherwise through the tag's bounce buffer as before. Reads stay 1 MiB (NAT_RCHUNK) a command,
 *                       writes 512 KB (NAT_WCHUNK: the whitelist's own limit, unchanged).
 *   iceufs_fifo=1       (sheng UfsSlotWaiter: a freed slot goes to the oldest waiter) takers of queued tags are served in
 *                       arrival order: each takes a ticket and only the oldest may take free tags.
 * Not taken: sheng's panic-reserved last slot (our close path waits for the slots and puts U-Boot's list back instead).
 */
static struct nat *nat;                 /* allocated by nat_start only */
static volatile bool coh_skip;          /* INST18W3 K12 probe (coh_probe): tag 0's read data page without maintenance */
static const char nat_noprdt[] = "no PRDT for this memory";
static LCK_MTX_DECLARE(nat_mtx, &iceufs_grp);
static int nat_tag_event, nat_irq_event;

/*
 * PERF1 item 8 (8 Dec, PORTQ O4), boot-arg iceufs_qos=1 (built in =1, pexpert/arm/pe_builtin_args.c; iceufs_qos=0 on a line =
 * as before): while the native queue has commands in flight (nat->in_flight > 0, under nat_mtx) the cores stay out of
 * retention -- every idle is WFI (osfmk/arm64/hakios_cpu_idle.c hakios_iceland_idle_hold_bit, bit 0x2; the USB host role
 * keeps bit 0x1). Our retention exit is 129 / 130 us (kaanapali.dtsi:252-270), against completions of tens of us that the
 * waiter sleeps for on the interrupt. Sheng's way first: UniXNU-sheng / ShengUfs have no CPU-idle hold for storage (all refs
 * of refs-surv3/UniXNU_UniXNU-sheng, refs/shengufs-2026-11-16b and -27b searched) -- sheng has none. Method: lenzhang
 * 9646151 NativeUfs CpuQos.h (BSD-2-Clause-Patent at that commit: piano_cpuidle_latency_hold from the first wait until
 * 10 ms after the last); ours holds exactly while commands are in flight (no linger), no new write kind (the idle path's own
 * choice of WFI). Inert without iceufs_native. Line "iceufs: native: qos: ..." at the start (with the spells so far).
 */
extern int hakios_iceland_idle_hold_bit(uint32_t bit, int on);
static void
nat_qos_hold(uint32_t before, uint32_t after)
{
	if (nat->qos == 0 || (before == 0) == (after == 0)) {
		return;
	}
	if (after != 0) {
		nat->n_qos++;
	}
	(void)hakios_iceland_idle_hold_bit(0x2, after != 0);
}

/*
 * GAIN8 item 8 (8 Dec, survey surv8 GAINS.md rank 20, owner-approved storage-path change), boot-arg iceufs_q31=1 (built in
 * =1, pexpert/arm/pe_builtin_args.c; iceufs_q31=0 on a line = as before: tags 1..8, no barrier). Sheng's way first:
 * ShengUfs is the 32-slot base this path already follows (one list of 32, tag 0 for single commands); it has no deeper
 * async queue or flush barrier of its own. Method: yzddmr6 onepluspad-2pro-macos fa7326e + ecd21f9 (BSD-2-Clause-Patent;
 * from lenzhang UniXNU-piano 223b22cc / e6b67916): all 31 queued slots in use, and a cache flush that is a barrier --
 * the commands started before it end first, none starts while it runs. Re-implemented here; values are this host's
 * (CAP.NUTRS + 1 = 32 slots, NAT_QD_MOST 31), nothing of their text taken.
 *   depth      nat_start: tags 1..31 (bounce buffers for 9..31 too: 23 MiB more wired; if one cannot be had the
 *              depth stays where the buffers stop, never below 8). Per request and round the cut is unchanged
 *              (NAT_WAVE_TAGS / NAT_QD_MOST): the deeper queue lets more requests run side by side.
 *   barrier    hakios_iceland_ufs_win_sync (RamBlock's "pages, sync, bitmap, sync"): new takers wait, the queued
 *              commands in flight end, then SYNCHRONIZE CACHE on tag 0 as before, then the takers go on. A sync
 *              therefore covers every write that had started, whichever thread started it.
 *   close      close_now with the lock held (reset-after's thread, close_before_jump): writes since the last sync are
 *              drained (3 s at most) and SYNCHRONIZE CACHE is sent BEFORE closing is set (run() refuses after it).
 *              Line "iceufs: closing: q31 flush ...". Not from a panic / interrupt context (no lock there).
 * UNTOUCHED: win_armed, win_inside, the whitelist (win_permitted, judged in each slot before its doorbell), the GPT
 * checks and the seat belt; this changes how many commands run at once and when a sync runs, not which are allowed.
 * Inert without iceufs_native.
 */
static bool
nat_q31(void)
{
	return nat_on && nat != NULL && nat->q31 != 0;
}

static void
nat_barrier_enter(void)
{
	lck_mtx_lock(&nat_mtx);
	nat->barrier++;
	nat->n_barriers++;
	while (nat->in_flight != 0 && !dead && !closing) {
		(void)lck_mtx_sleep(&nat_mtx, LCK_SLEEP_DEFAULT, (event_t)&nat_tag_event, THREAD_UNINT);
	}
	lck_mtx_unlock(&nat_mtx);
}

static void
nat_barrier_leave(bool synced)
{
	lck_mtx_lock(&nat_mtx);
	if (synced) {
		nat->wsince = 0;        /* (no queued write ran while the barrier was held: in_flight 0, no taker) */
	}
	nat->barrier--;
	thread_wakeup((event_t)&nat_tag_event);
	lck_mtx_unlock(&nat_mtx);
}

/* close_now, iceufs_mtx held, before closing: the queue drained (3 s at most), then SYNCHRONIZE CACHE; one line */
static void close_say(const char *line);
static void
nat_close_flush(void)
{
	const char *problem = "the queue did not drain in 3 s";
	uint64_t deadline, blocks;
	char line[120];

	lck_mtx_lock(&nat_mtx);
	nat->barrier++;                 /* kept: closing follows, nothing more is queued */
	nat->n_barriers++;
	lck_mtx_unlock(&nat_mtx);
	clock_interval_to_deadline(3, NSEC_PER_SEC, &deadline);
	while (nat->in_flight != 0 && !dead && mach_absolute_time() < deadline) {
		delay_for_interval(1, NSEC_PER_MSEC);
	}
	blocks = nat->wsince;
	if (nat->in_flight == 0 && !dead) {
		problem = win_sync_locked();
		if (problem == NULL) {
			nat->wsince = 0;
		}
	}
	snprintf(line, sizeof(line), "iceufs: closing: q31 flush: %llu blocks since the last sync, SYNCHRONIZE CACHE %s\n",
	    blocks, problem == NULL ? "done" : problem);
	close_say(line);
}
static const char nat_refused[] = "REFUSED by the whitelist (nothing rung)";
#define NAT_ADD(field, v)       __atomic_fetch_add(&nat->field, (v), __ATOMIC_RELAXED)

static void
nat_clean(vm_offset_t a, size_t n)
{
	for (vm_offset_t l = a & ~63ul; l < a + n; l += 64) {
		__asm__ volatile ("dc cvac, %0" : : "r" (l) : "memory");
	}
	__asm__ volatile ("dsb sy" ::: "memory");
}

static void
nat_inval(vm_offset_t a, size_t n)
{
	for (vm_offset_t l = a & ~63ul; l < a + n; l += 64) {
		__asm__ volatile ("dc civac, %0" : : "r" (l) : "memory");
	}
	__asm__ volatile ("dsb sy" ::: "memory");
}

static bool
nat_can_sleep(void)
{
	return ml_get_interrupts_enabled() && !ml_at_interrupt_context() && get_preemption_level() == 0;
}

/* S4 (153ub/156ub): GIC SPI 265, interrupt context; our bits cleared (write 1 to clear), anything else gives the line up */
static void
nat_irq(__unused void *context, uint32_t intid)
{
	uint32_t is = rd(hc + REG_IS);

	nat->n_irq++;
	if (nat->rst_on != 0 && (is & IS_FATAL_RST)) {
		nat->fatal_is |= is & IS_FATAL_RST;   /* S2: the waiters abort to nat_recover */
	}
	if (is & IS_UTRCS) {
		wr(hc + REG_IS, IS_UTRCS);
		nat->n_irq_done++;
	}
	if (nat->ah8_on && (is & (IS_UHES | IS_UHXS))) {
		wr(hc + REG_IS, is & (IS_UHES | IS_UHXS));
		nat->n_h8_enter += (is & IS_UHES) != 0;
		nat->n_h8_exit += (is & IS_UHXS) != 0;
		is &= ~(IS_UHES | IS_UHXS);
	}
	if (is & ~IS_UTRCS) {
		gic_v3_spi_mask(intid);
		nat->irq_masked = true;
		nat->other_is = is;
	}
	thread_wakeup((event_t)&nat_irq_event);
	if (nat->spin_us != 0) {
		__asm__ volatile ("sev" ::: "memory");  /* kit1: a waiter spinning in WFE on another core looks again now */
	}
}

/*
 * kit1, iceufs_zc: true when [va, va + len) of kernel memory can be a command's data directly: on a 64-byte line (no line
 * shared with other data at either end: len is whole blocks), every page with a physical address, and at most
 * NAT_PRDT_MOST PRDT entries as nat_prdt_add would merge them (contiguous pieces, NAT_SEG each at most).
 */
static bool
nat_reachable(vm_offset_t va, size_t len)
{
	uint64_t next = 0;
	uint32_t entries = 0, seg = 0;

	if ((va & 63) != 0 || (len & 63) != 0) {
		return false;
	}
	for (size_t off = 0; off < len;) {
		uint32_t chunk = (uint32_t)LESSER_U64(PAGE_SIZE - ((va + off) & PAGE_MASK), len - off);
		uint64_t pa = kvtophys(va + off);

		if (pa == 0) {
			return false;
		}
		if (entries == 0 || pa != next || seg + chunk > NAT_SEG) {
			entries++;
			seg = 0;
		}
		seg += chunk;
		next = pa + chunk;
		off += chunk;
	}
	return entries <= NAT_PRDT_MOST;
}

/* S3 (152ub): the list base to ours (on) or back to U-Boot's; nothing may be rung; iceufs_mtx held (or the close) */
static const char *
nat_list_set(bool on)
{
	uint32_t lo = on ? (uint32_t)nat->pa : nat->uboot_lo, hi = on ? (uint32_t)(nat->pa >> 32) : nat->uboot_hi;
	uint64_t t0;

	if (rd(hc + REG_UTRLDBR) != 0) {
		return "a command is in the list";
	}
	if (!(rd(hc + REG_HCS) & HCS_UTRLRDY)) {
		return "the list is not ready (HCS)";
	}
	wr(hc + REG_UTRLRSR, 0);
	__asm__ volatile ("dsb sy" ::: "memory");
	for (t0 = now_us(); (rd(hc + REG_UTRLRSR) & 1) && now_us() - t0 < 1000;) {
	}
	wr(hc + REG_UTRLBA, lo);
	wr(hc + REG_UTRLBAU, hi);
	__asm__ volatile ("dsb sy" ::: "memory");
	wr(hc + REG_UTRLRSR, 1);
	__asm__ volatile ("dsb sy" ::: "memory");
	if ((rd(hc + REG_UTRLBA) & ~0x3ffu) != (lo & ~0x3ffu) || rd(hc + REG_UTRLBAU) != hi || !(rd(hc + REG_UTRLRSR) & 1)) {
		return "the list base or run-stop did not take";
	}
	nat_on = on;
	__asm__ volatile ("dmb sy" ::: "memory");
	return NULL;
}

/* a slot left harmless: a zero UPIU (NOP OUT), no PRDT */
static void
nat_slot_reset(uint32_t t)
{
	volatile uint32_t *d = (volatile uint32_t *)NAT_UTRD(t);

	bzero((void *)(NAT_UCD(t) + UCD_CMD), 32);
	d[7] = (UCD_PRDT / 4) << 16;
	nat_clean(NAT_UCD(t) + UCD_CMD, 32);
	nat_clean((vm_offset_t)d, 32);
}

/*
 * Tag t's descriptor and command descriptor for c, its data at va (c->length bytes, kernel memory of ours), then the
 * whitelist on the command as it sits there: NULL when it may be rung, nat_refused when the whitelist refuses it (said
 * as run() says it), or why not. The tag is the caller's.
 */
static const char *
nat_prepare(uint32_t t, const struct cmd *c, vm_offset_t va)
{
	volatile uint32_t *d = (volatile uint32_t *)NAT_UTRD(t);
	vm_offset_t u = NAT_UCD(t);
	uint32_t prdt = 0;
	uint8_t check[32];

	bzero((void *)u, UCD_PRDT);
	if (c->read || c->write) {
		for (uint32_t off = 0; off < c->length;) {
			uint32_t chunk = LESSER_U32(PAGE_SIZE - ((va + off) & PAGE_MASK), c->length - off);

			if (!nat_prdt_add((uint32_t *)(u + UCD_PRDT), &prdt, kvtophys(va + off), chunk)) {
				nat_slot_reset(t);
				return nat_noprdt;
			}
			off += chunk;
		}
		if (c->write && nat->wkeep != 0) {
			nat_clean(va, c->length);       /* stor-1, iceufs_wkeep: a write's data reach memory and stay cached */
		} else if (!(coh_skip && t == 0 && c->read)) {  /* (INST18W3 K12: the probe's read only, coh_probe) */
			nat_inval(va, c->length);       /* (a write's data reach memory here: clean + invalidate) */
		}
	}
	memcpy((void *)(u + UCD_CMD), c->upiu, 32);
	((uint8_t *)u)[UCD_CMD + 3] = (uint8_t)t;      /* the task tag = the slot */
	d[0] = 1u << 28 | (c->read ? 2u << 25 : c->write ? 1u << 25 : 0) | (nat->irq_use ? 1u << 24 : 0);
	d[1] = 0;
	d[2] = 0x0f;                                    /* OCS invalid until the controller writes it */
	d[3] = 0;
	d[4] = (uint32_t)NAT_UCD_PA(t);
	d[5] = (uint32_t)(NAT_UCD_PA(t) >> 32);
	d[6] = (UCD_RESP / 4) << 16 | (512 / 4);
	d[7] = (UCD_PRDT / 4) << 16 | prdt;
	nat_clean((vm_offset_t)d, 32);
	nat_clean(u, UCD_PRDT + 16 * (prdt ? prdt : 1));
	memcpy(check, (const void *)(u + UCD_CMD), 32);
	if (!ufs_permitted(check, d[0])) {
		n_refused++;
		if (n_refusals++ < 256) {
			uint8_t op = check[16];

			say("REFUSED: op %#x LUN %#x LBA %llu, %u B\n", op, check[2], (op & 0xe0) == 0x20 ? (uint64_t)be32(check + 18) :
			    (op & 0xe0) == 0x80 ? be64(check + 18) : 0, be32(check + 12));
		}
		nat_slot_reset(t);
		return nat_refused;
	}
	return NULL;
}

/*
 * The tags of `mask` rung together and waited for, `us` at most (2 s once the run is closing; sleeping on the interrupt when it is in use, else polled,
 * sleeping 1 ms at a time after the first ms when this thread may sleep); each one still rung then cleared (UTRLCLR,
 * 100 ms at most). done: the tags that completed by themselves; cleared: those UTRLCLR cleared; the rest are stuck.
 */
static void
nat_ring_wait(uint32_t mask, uint64_t us, uint32_t *done, uint32_t *cleared, bool *aborted)
{
	uint32_t left, epoch = nat->rst_epoch;
	uint64_t t0;
	boolean_t intr;
	bool spun = false;

	*aborted = false;
	intr = ml_set_interrupts_enabled(FALSE);
	wr(hc + REG_UTRLDBR, mask);                     /* write 1 to set: these tags' bits only */
	(void)ml_set_interrupts_enabled(intr);
	for (t0 = now_us(); (left = rd(hc + REG_UTRLDBR) & mask) != 0;) {
		uint64_t waited = now_us() - t0;
		bool irq = nat->irq_use && !nat->irq_masked;

		if (nat->rst_on != 0 && !nat->rst_running) {
			/* S2: a recovery was asked for, finished meanwhile, or a fatal IS bit is up */
			if (nat->fatal_is != 0 || nat->rst_want != 0 || nat->rst_epoch != epoch) {
				*aborted = true;
				break;
			}
			if (rd(hc + REG_IS) & IS_FATAL_RST) {
				nat->fatal_is |= rd(hc + REG_IS) & IS_FATAL_RST;
				*aborted = true;
				break;
			}
		}

		if (waited > us || (closing && waited > 2000000)) {
			__asm__ volatile ("dsb sy" ::: "memory");       /* one more sample after the deadline (151ub) */
			left = rd(hc + REG_UTRLDBR) & mask;
			break;
		}
		/* kit1, iceufs_spin_us (sheng's native-ufs-spin-us): first a short spin, one WFE a poll, then the sleep below */
		if (irq && waited < nat->spin_us && nat->aspin != 0 && nat->in_flight > NAT_WAVE_TAGS) {
			if (!spun) {
				spun = true;            /* stor-1, iceufs_aspin: the queue is busy, no spin for this wait */
				NAT_ADD(n_nospin, 1);
			}
		} else if (irq && waited < nat->spin_us && nat_can_sleep()) {
			if (!spun) {
				spun = true;
				NAT_ADD(n_spun, 1);
			}
			__asm__ volatile ("wfe" ::: "memory");
			continue;
		}
		if ((irq || waited > 1000) && nat_can_sleep()) {
			assert_wait_timeout((event_t)&nat_irq_event, THREAD_UNINT, irq ? 10 : 1, NSEC_PER_MSEC);
			if ((rd(hc + REG_UTRLDBR) & mask) != left || (irq && nat->irq_masked)) {
				clear_wait(current_thread(), THREAD_AWAKENED);
			} else {
				NAT_ADD(n_sleeps, 1);
				(void)thread_block(THREAD_CONTINUE_NULL);
			}
		}
	}
	*done = mask & ~left;
	*cleared = 0;
	for (uint32_t m = *aborted ? 0 : left; m != 0; m &= m - 1) {
		uint32_t bit = m & (~m + 1);

		NAT_ADD(n_timeouts, 1);
		wr(hc + REG_UTRLCLR, ~bit);             /* S7 (155ub): write 0 to clear, this slot only */
		__asm__ volatile ("dsb sy" ::: "memory");
		for (t0 = now_us(); (rd(hc + REG_UTRLDBR) & bit) && now_us() - t0 < 100000;) {
		}
		if (rd(hc + REG_UTRLDBR) & bit) {
			NAT_ADD(n_clear_failed, 1);
		} else {
			NAT_ADD(n_cleared, 1);
			*cleared |= bit;
		}
	}
	if (!(nat->irq_use && !nat->irq_masked) && (rd(hc + REG_IS) & IS_UTRCS)) {
		wr(hc + REG_IS, IS_UTRCS);              /* (polled: the completion bit is ours to clear on our list) */
	}
}

/* tag t's outcome: its OCS, and its response UPIU into response[64] */
static uint8_t
nat_collect(uint32_t t, uint8_t *response)
{
	volatile uint32_t *d = (volatile uint32_t *)NAT_UTRD(t);

	nat_inval((vm_offset_t)d, 32);
	nat_inval(NAT_UCD(t) + UCD_RESP, 64);
	memcpy(response, (const void *)(NAT_UCD(t) + UCD_RESP), 64);
	return (uint8_t)(d[2] & 0xff);
}

/*
 * ---- S2: the host reset and requeue (iceufs_reset=1) ---------------------------------------------------------------
 * On a fatal IS bit, a stuck slot, a write's missed deadline, or a failed Hibern8 exit on wake: the finished tags are
 * completed (their done bits stand), the IRQ is masked (IE 0 in the header, the GIC line here), the rest is taken back
 * and the reset runs on a thread (hakios_iceland_ufs_reset.h: HCE 0->1, the snapshot's vendor registers and UniPro
 * attributes, DME_LINKSTARTUP, the snapshot's power mode, the request list, NOP OUT, fDeviceInit, unit-attention TUR).
 * Each taken-back command is then re-judged by nat_prepare (ufs_permitted / win_permitted, exactly as a fresh command)
 * and re-rung, at most UFS_RST_TRIES rings in all. A write is requeued only because it is idempotent: the same WRITE(10)
 * of the same bytes (the caller's buffer, or the tag's bounce copy, still held) to the same LBA range, and nothing that
 * depends on it was acknowledged (a FUA write is on the medium when acknowledged; a cached write's order is the sync's).
 * No write kind outside the S8-5 windows can pass the re-judgement. A failed reset sets `dead` (today's behaviour).
 * One recovery at a time: rst_want asks, the iceufs_mtx holder runs it (nat_recover_locked), queued waiters abort
 * their waits and ask (nat_recover); a wait entered before the reset sees the epoch change and judges nothing across
 * it. iceufs_reset=0: none of this.
 */
static bool
rst_active(void)
{
	return nat != NULL && nat->rst_running != 0;
}

static bool
rst_can_recover(void)
{
	return nat_on && nat != NULL && nat->rst_on != 0 && nat->snap.taken && !dead && !closing &&
	       nat->rst_running == 0;
}

static uint32_t
rst_rd(__unused void *ctx, uint32_t off)
{
	return rd(hc + off);
}

static void
rst_wr(__unused void *ctx, uint32_t off, uint32_t v)
{
	wr(hc + off, v);
}

static void
rst_delay_us(__unused void *ctx, uint32_t us)
{
	uint64_t t0 = now_us();

	while (now_us() - t0 < us) {
	}
}

static void
rst_sleep_ms(__unused void *ctx, uint32_t ms)
{
	delay_for_interval(ms, NSEC_PER_MSEC);
}

static bool
rst_wait_reg(__unused void *ctx, uint32_t off, uint32_t mask, uint32_t val, uint32_t ms)
{
	uint64_t t0 = now_us();

	while ((rd(hc + off) & mask) != val) {
		if (now_us() - t0 > (uint64_t)ms * 1000) {
			return false;
		}
	}
	return true;
}

static bool
rst_uic(__unused void *ctx, uint32_t cmd, uint32_t a1, uint32_t a3, uint32_t *val, uint32_t follow,
    const char **why)
{
	uint32_t want = IS_UCCS | follow, is;
	uint64_t t0;

	if (!(rd(hc + REG_HCS) & HCS_UCRDY)) {
		*why = "UCRDY 0";
		return false;
	}
	if (rd(hc + REG_IS) & IS_UCCS) {
		wr(hc + REG_IS, IS_UCCS);
	}
	wr(hc + REG_UCMDARG1, a1);
	wr(hc + REG_UCMDARG2, 0);
	wr(hc + REG_UCMDARG3, a3);
	__asm__ volatile ("dsb sy" ::: "memory");
	wr(hc + REG_UICCMD, cmd);
	for (t0 = now_us(); ((is = rd(hc + REG_IS)) & want) != want && now_us() - t0 < 500000;) {
	}
	wr(hc + REG_IS, is & want);
	if ((is & want) != want) {
		*why = "uic timeout";
		return false;
	}
	if ((rd(hc + REG_UCMDARG2) & 0xff) != 0) {
		*why = "uic error";
		return false;
	}
	if (val != NULL) {
		*val = rd(hc + REG_UCMDARG3);
	}
	return true;
}

static bool
rst_start_queue(__unused void *ctx, const char **why)
{
	wr(hc + REG_UTRLBA, (uint32_t)nat->pa);
	wr(hc + REG_UTRLBAU, (uint32_t)(nat->pa >> 32));
	__asm__ volatile ("dsb sy" ::: "memory");
	wr(hc + REG_UTRLRSR, 1);
	__asm__ volatile ("dsb sy" ::: "memory");
	if (!(rd(hc + REG_UTRLRSR) & 1)) {
		*why = "queue not running";
		return false;
	}
	return true;
}

/* NOP OUT on tag 0: a zero UPIU, no CDB and no data, so nothing it does can touch storage */
static bool
rst_nop(__unused void *ctx, uint32_t timeout_us)
{
	struct cmd c;
	uint32_t done, cleared;
	bool aborted = false;

	bzero(&c, sizeof(c));           /* zero UPIU = NOP OUT; the whitelist lets it only mid-reset */
	if (nat_prepare(0, &c, buffer) != NULL) {
		return false;
	}
	nat_ring_wait(1u, timeout_us, &done, &cleared, &aborted);
	return (done & 1) != 0 && !aborted;
}

static bool
rst_query(__unused void *ctx, uint8_t op, uint8_t idn, uint32_t *val)
{
	return query(op == 0x06 ? 0x81 : 0x01, op, idn, val) == NULL;    /* SET FLAG is a write request */
}

static int
rst_scsi(__unused void *ctx, uint8_t lun, const uint8_t *cdb, uint32_t len, __unused uint32_t *status)
{
	uint8_t response[64];
	struct cmd c;
	const char *problem;

	make(&c, cdb, len, 0);
	if (lun == WLUN_UFS_DEVICE) {
		c.upiu[2] = WLUN_UFS_DEVICE;        /* the wake path's SSU, through the same whitelist door */
		waking = true;
	}
	problem = run(&c, response);
	if (lun == WLUN_UFS_DEVICE) {
		waking = false;
	}
	return problem == NULL ? 0 : 1;
}

static void
rst_failed(__unused void *ctx, uint32_t attempt, const char *step, const char *why)
{
	printf("ufsrst: attempt %u failed at %s: %s\n", attempt, step, why);
}



/* the reset itself; iceufs_mtx held, rst_running set; true when the link is usable again */
static bool
nat_recover_run(void)
{
	struct ufsrst_port port = { NULL, rst_rd, rst_wr, rst_delay_us, rst_sleep_ms, rst_wait_reg,
	    rst_uic, rst_start_queue, rst_nop, rst_query, rst_scsi, rst_failed };
	uint32_t ie = rd(hc + REG_IE), att = 0;
	bool ok;
	const char *step = "", *why = "";

	if (nat->irq_attached) {
		gic_v3_spi_mask(GIC_UFS_INTID);
		nat->irq_masked = true;
	}
	thread_wakeup((event_t)&nat_irq_event);
	thread_wakeup((event_t)&nat_tag_event);
	ok = ufsrst_restore(&port, &nat->snap, &step, &why, &att);
	wr(hc + REG_IS, rd(hc + REG_IS) & IS_FATAL_RST);    /* clear any fatal bit the reset left */
	if (ok) {
		nat->n_rst++;
		wr(hc + REG_AHIT, nat->ah8_on ? NAT_AHIT : nat->ahit_saved);
		if (nat->ah8_cfg_on) {
			wr(hc + REG_AH8_CFG, rd(hc + REG_AH8_CFG) | AH8_CLK_REQ);
			(void)rd(hc + REG_AH8_CFG);
		}
		__asm__ volatile ("dsb sy" ::: "memory");
		printf("ufsrst: HCE ok\n");
		printf("ufsrst: link ok gear %u/%u\n", nat->snap.local[UFS_RST_TXGEAR_AT],
		    nat->snap.local[UFS_RST_RXGEAR_AT]);
		printf("ufsrst: ok attempt %u\n", att);
	} else {
		nat->n_rst_fail++;
		dead = true;    /* a failed reset leaves the transport down, as before */
		printf("ufsrst: FAILED at %s (%s)\n", step, why);
	}
	wr(hc + REG_IE, ok ? ie : 0);
	lck_mtx_lock(&nat_mtx);
	nat->rst_running = 0;
	nat->rst_want = 0;
	nat->fatal_is = 0;
	if (ok) {
		nat->rst_epoch++;
	}
	lck_mtx_unlock(&nat_mtx);
	if (ok && nat->irq_attached) {
		/* the line comes back even if a fatal bit had masked it: the reset cleared the bit */
		nat->irq_masked = false;
		nat->other_is = 0;
		gic_v3_spi_unmask(GIC_UFS_INTID);
	}
	thread_wakeup((event_t)&nat_tag_event);
	thread_wakeup((event_t)&nat_irq_event);
	return ok;
}

/* iceufs_mtx held */
static bool
nat_recover_locked(void)
{
	if (!rst_can_recover()) {
		return false;
	}
	lck_mtx_lock(&nat_mtx);
	nat->rst_want = 1;
	nat->rst_running = 1;
	nat->fatal_is = 0;
	lck_mtx_unlock(&nat_mtx);
	thread_wakeup((event_t)&nat_irq_event);
	thread_wakeup((event_t)&nat_tag_event);
	return nat_recover_run();
}

/* no lock held (queued waiters, the test sysctl): ask, then run it or find it run */
static bool
nat_recover(void)
{
	uint32_t epoch = nat != NULL ? nat->rst_epoch : 0;
	bool ok;

	if (nat == NULL || !nat_on || nat->rst_on == 0 || !nat->snap.taken || closing || dead) {
		return false;   /* (a recovery another thread runs blocks on iceufs_mtx below, then epoch) */
	}
	lck_mtx_lock(&nat_mtx);
	nat->rst_want = 1;
	lck_mtx_unlock(&nat_mtx);
	thread_wakeup((event_t)&nat_irq_event);
	thread_wakeup((event_t)&nat_tag_event);
	lck_mtx_lock(&iceufs_mtx);
	if (nat->rst_epoch != epoch) {
		lck_mtx_unlock(&iceufs_mtx);
		return !dead;
	}
	ok = nat_recover_locked();
	lck_mtx_unlock(&iceufs_mtx);
	return ok;
}

/*
 * iceufs_rtest=1: machdep.iceufs_reset_test (absent without the word: ENOENT). Root writes 1: the queue is drained
 * (1 s at most) and the same reset runs; refused EBUSY unless the transport is then idle, no write is in flight and
 * no recovery runs. Inert without iceufs_native=1 and iceufs_reset=1.
 */
/* the one reset the test runs, for the sysctl and for the iceufs_rtest=2 self-trigger: the drain, the refusal, then nat_recover */
static int
rst_test_run(void)
{
	if (dead) {
		return ENODEV;
	}
	for (unsigned ms = 0; ms < 1000 && (nat->in_flight != 0 || in_run != 0); ms++) {
		delay_for_interval(1, NSEC_PER_MSEC);
	}
	if (nat->in_flight != 0 || in_run != 0 || nat->wr_flight != 0 || nat->rst_running != 0) {
		return EBUSY;
	}
	printf("ufsrst: test requested\n");
	return nat_recover() ? 0 : EIO;
}

static int
rst_test_sysctl SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	uint32_t want = 0;
	int v = 0, changed = 0, error;

	if (!PE_parse_boot_argn("iceufs_rtest", &want, sizeof(want)) || want != 1) {
		return ENOENT;
	}
	if (nat == NULL || !nat_on || nat->rst_on == 0 || !nat->snap.taken) {
		return ENOENT;
	}
	error = sysctl_io_number(req, 0, sizeof(v), &v, &changed);
	if (error != 0 || !changed) {
		return error;
	}
	if (v != 1) {
		return EINVAL;
	}
	return rst_test_run();
}
SYSCTL_PROC(_machdep, OID_AUTO, iceufs_reset_test, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0,
    rst_test_sysctl, "I", "iceufs_rtest=1: write 1 to run the UFS host reset");

/*
 * iceufs_rtest=2 (NOT built in; sudo is not on the tablet and no sudoers file can go into the RAM image): the kernel runs the one
 * S2 reset itself, at the uptime in iceufs_rtest_at (seconds, default 480): the same drain and idle / no-write-in-flight refusal as
 * the sysctl. A refusal (EBUSY) is tried again every 10 s, 6 times at most; at most one reset ever runs. Lines "ufsrst: selftest ...".
 */
static void
rst_selftest_thread(__unused void *arg, __unused wait_result_t wr)
{
	uint32_t at = 480;
	uint64_t ns;
	int rc = ENOENT;

	(void)PE_parse_boot_argn("iceufs_rtest_at", &at, sizeof(at));
	for (;;) {
		absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
		if (ns / NSEC_PER_SEC >= at) {
			break;
		}
		delay_for_interval(1, NSEC_PER_SEC);
	}
	for (unsigned try = 0; try < 6; try++) {
		if (nat == NULL || !nat_on || nat->rst_on == 0 || !nat->snap.taken) {
			printf("ufsrst: selftest at %u s: no native transport with iceufs_reset yet (try %u)\n", at, try);
			rc = ENOENT;
		} else {
			rc = rst_test_run();
			printf("ufsrst: selftest at %u s: reset %s (%d%s)\n", at, rc == 0 ? "done" : "not done", rc,
			    rc == EBUSY ? ": busy, a write or command was in flight" : "");
			if (rc != EBUSY) {
				return;
			}
		}
		delay_for_interval(10, NSEC_PER_SEC);
	}
	printf("ufsrst: selftest gave up (last %d)\n", rc);
}

/* run()'s command on tag 0 of our list, through `buffer` as before; iceufs_mtx held (run() checked closing / dead) */
static const char *
nat_run0(const struct cmd *c, uint8_t *response)
{
	uint32_t done = 0, cleared = 0, ring = 0;
	const char *problem;
	uint8_t ocs;

	if (c->length > BUF_SIZE) {
		return "too long";
	}
	for (;;) {
		bool aborted = false;

		problem = nat_prepare(0, c, buffer);        /* S2: every re-ring re-judged here */
		if (problem != NULL) {
			return problem;
		}
		n_rung++;
		if (c->write) {
			__atomic_fetch_add(&nat->wr_flight, 1, __ATOMIC_RELAXED);
		}
		/* stor-1, iceufs_tmo: tag 0's commands that change the medium get the write deadline */
		nat_ring_wait(1u, c->write || c->upiu[16] == 0x35 ? nat->tmo_wr : 2000000, &done, &cleared, &aborted);
		if (c->write) {
			__atomic_fetch_sub(&nat->wr_flight, 1, __ATOMIC_RELAXED);
		}
		if (!aborted && nat->fatal_is == 0 && (done & 1)) {
			break;
		}
		/* taken back, fatal, or not done: reset and ring again (inner reset commands never recurse) */
		if (rst_can_recover() && ++ring < UFS_RST_TRIES) {
			nat_slot_reset(0);
			if (nat_recover_locked()) {
				printf("ufsrst: requeued 1\n");
				continue;
			}
			return "the slot was left stuck earlier: not used any more";
		}
		if (!(done & 1)) {
			if (!(cleared & 1)) {
				if (!aborted) {
					dead = true;
				}
				return "no completion in time, and UTRLCLR did not clear it";
			}
			nat_slot_reset(0);
			return "timed out: the slot was cleared (UTRLCLR)";
		}
		break;          /* aborted with the completion in: collect it as before */
	}
	ocs = nat_collect(0, response);
	if (ocs != 0) {
		problem = "the controller reports an error (OCS)";
	} else if (response[6] != 0 || response[7] != 0) {
		problem = "the device reports an error (response / SCSI status)";
	}
	if (problem != NULL && said_fail++ < 8) {
		say("  OCS %#x, response %#x, status %#x, sense key %#x asc %#x/%#x\n", ocs, response[6], response[7],
		    response[32 + 2 + 2] & 0xf, response[32 + 2 + 12], response[32 + 2 + 13]);
	}
	if (c->read && !coh_skip) {     /* (INST18W3 K12: not for the probe's read, coh_probe) */
		nat_inval(buffer, c->length);
	}
	nat_slot_reset(0);
	return problem;
}

static void
nat_read16(struct cmd *c, uint64_t lba, uint32_t blocks)
{
	uint8_t cdb[16] = { 0x88 };

	for (int i = 0; i < 8; i++) {
		cdb[2 + i] = (uint8_t)(lba >> (56 - 8 * i));
	}
	put_be32(cdb + 10, blocks);
	make(c, cdb, 16, blocks * BLOCK);
}

/*
 * ---- The queue depth word (UP-ufsmq, 21 Dec 2026): iceufs_mq=N, iceufs_mqw=1 -----------------------------------------------
 * Boot words, code default 0, NOT built in. Without iceufs_mq every line below this comment is dead weight: nat_rw_fua goes
 * straight to nat_rw_core with the old arguments (a NULL account, NAT_WAVE_TAGS), dev_read's and cread's hooks see mq_n == 0.
 * Method (from the survey row UniXNU-fuxi acd107c "UFS 4.0 zero-copy DMA", which is its ShengUfs.patch / RamBlock.patch; ShengUfs
 * is BSD-2-Clause, RamBlock NOASSERTION, UniXNU-fuxi has no licence file: read for the idea only, nothing copied): more commands
 * of one request in flight on the legacy doorbell, the data DMA'd straight into the caller's pages. THIS DRIVER ALREADY HAD
 * MOST OF IT (the survey row said "one transfer at a time": that is only tag 0): up to 31 queued tags, zero copy into kernel
 * memory (iceufs_zc, nat_reachable), waves, the flush barrier, the reset and requeue. What this adds, all of it on top of
 * nat_rw_core and nat_prepare, so every command is still judged by ufs_permitted in its own slot before its doorbell:
 *   1. iceufs_mq=N   a wave request (more than NAT_WAVE blocks; reads, and with iceufs_mqw=1 writes too) keeps N tags in
 *                    flight a round instead of NAT_WAVE_TAGS (4). N is clamped at start to CAP.NUTRS (the controller's slot
 *                    count - 1: tag 0 stays run()'s, which also carries every query / NOP OUT / reset command; there is no task
 *                    management use and no other reserved slot), to nat->qd, and to (qd + 1) / 2 so a second request always
 *                    finds tags. A read request through /dev/iceufs0[sN] (dev_read: it was tag 0, 512 KB at a time, under
 *                    iceufs_mtx, through `buffer`) goes the queue's way straight into its destination when the request is whole
 *                    blocks, its destination is on a 64-byte line, and its range lies inside the partition and the unit
 *                    (nat_mq_read); any check that fails, or any error, sends THAT request the old way.
 *   2. iceufs_mqw=1  the writes of the Data store (win_write_fua) are widened too. Read only without it. The write guards are
 *                    all in front, unchanged: win_armed / win_inside before nat_rw_fua, and again on the wrapper's way in, then
 *                    ufs_permitted per command in nat_prepare. FUA, the barrier (iceufs_q31) and SYNCHRONIZE CACHE ordering are
 *                    nat_rw_core's, untouched: a round waits for ALL its commands before the next starts.
 *   3. self-test     before mq is on, with the tablet's own U-Boot reference (fnv of LUN 0 blocks 0..1023): the same 4 MB read at
 *                    depth 1, then through the widened wave, must equal it; a 700-block read from block 13 into a destination 64
 *                    bytes into a page must equal that slice. Failure: mq stays off, the path is unchanged.
 *   4. trip          any error in a widened request, or any retry / timeout / UTRLCLR / host reset counted while it ran (the
 *                    counters are global, so another request's trouble trips it too: conservative), sets mq_n = 0 for the rest
 *                    of the boot. Commands already rung are never abandoned: nat_rw_core waits for every tag of a round, so
 *                    "drain" is what it always does; the next round of a running request already uses 4 tags (nat_mq_live).
 *                    A write is never re-rung here: the reset path's idempotent requeue is nat_rw_core's own, as before.
 *   5. counters      "iceufs: mq: ..." every 10 s while a widened request ends, one line on a trip, one at the close.
 * Values: slot count from CAP (this host: NUTRS 31); PRDT limits are NAT_PRDT_MOST (128, the command descriptor's room) and
 * NAT_SEG (256 KiB, the 18-bit byte count), unchanged, nothing of fuxi's 64 entries / 1 MiB / 8 slots. A command is 256 KiB
 * (NAT_WAVE blocks) as before, so N is also the MiB-ish depth: 8 tags = 2 MiB in flight.
 * Not done: a rolling window (refill as each command ends): K11 iceufs_pipe tried a pipelined variant of the reads and was
 * reverted for no gain on the tablet (b89b413b); the vector store entry points of RamBlock.patch (readv / writev) have no
 * caller in this tree (the storage archive is built apart).
 */
enum { MQ_WHY_NONE, MQ_WHY_ERROR, MQ_WHY_TROUBLE, MQ_WHY_SELFTEST, MQ_WHY_CAP };
enum { MQ_FB_ALIGN, MQ_FB_BOUNDS, MQ_FB_UNREACH, MQ_FB_OFF };

struct nat_mqs {                        /* one widened request's account, filled by nat_rw_core when it is given one */
	uint64_t cmds, zc, bytes, rounds, flight, unreach;
	uint32_t max;
};

/* the tags a round may take now: the word's N while it is on, NAT_WAVE_TAGS once it has tripped */
static uint32_t
nat_mq_live(void)
{
	uint32_t n = __atomic_load_n(&nat->mq_n, __ATOMIC_RELAXED);

	return n != 0 ? n : NAT_WAVE_TAGS;
}

/* everything the recovery counters have seen so far: a change while a widened request ran trips the word */
static uint64_t
nat_mq_trouble(void)
{
	return __atomic_load_n(&nat->n_retries, __ATOMIC_RELAXED) + __atomic_load_n(&nat->n_timeouts, __ATOMIC_RELAXED) +
	       __atomic_load_n(&nat->n_cleared, __ATOMIC_RELAXED) + __atomic_load_n(&nat->n_clear_failed, __ATOMIC_RELAXED) +
	       __atomic_load_n(&nat->n_rst, __ATOMIC_RELAXED) + __atomic_load_n(&nat->n_rst_fail, __ATOMIC_RELAXED);
}

/* the counter line; `final`: the close's (close_say: no console from interrupt-disabled context); `since`: the last line's time */
static void
nat_mq_line(bool final, uint64_t since)
{
	char line[400];
	uint64_t now = now_us(), dt = now > since && now - since != 0 ? now - since : 1, b0 = nat->mq_cnt[0][3],
	    b1 = nat->mq_cnt[1][3];
	uint32_t avg10 = nat->mq_rounds != 0 ? (uint32_t)(nat->mq_flight * 10 / nat->mq_rounds) : 0;

	snprintf(line, sizeof(line),
	    "iceufs: mq: N=%u w=%u %s | rd req %llu cmd %llu zc %llu %llu MB %llu MB/s | wr req %llu cmd %llu zc %llu %llu MB %llu MB/s |"
	    " tag0 %llu queued %llu | in flight max %u avg %u.%u | old way: align %llu bounds %llu unreach %llu off %llu | err %llu\n",
	    nat->mq_want, nat->mq_w, nat->mq_n != 0 ? "ON" : nat->mq_why == MQ_WHY_SELFTEST ? "OFF(self-test)" :
	    nat->mq_why == MQ_WHY_CAP ? "OFF(CAP)" : nat->mq_why == MQ_WHY_ERROR ? "OFF(error)" : "OFF(trouble)",
	    nat->mq_cnt[0][0], nat->mq_cnt[0][1], nat->mq_cnt[0][2], b0 >> 20, ((b0 - nat->mq_last_bytes[0]) * 1000000 / dt) >> 20,
	    nat->mq_cnt[1][0], nat->mq_cnt[1][1], nat->mq_cnt[1][2], b1 >> 20, ((b1 - nat->mq_last_bytes[1]) * 1000000 / dt) >> 20,
	    n_rung, nat->n_cmds, nat->mq_max, avg10 / 10, avg10 % 10, nat->mq_fb[MQ_FB_ALIGN], nat->mq_fb[MQ_FB_BOUNDS],
	    nat->mq_fb[MQ_FB_UNREACH], nat->mq_fb[MQ_FB_OFF], nat->mq_err);
	nat->mq_last_bytes[0] = b0;
	nat->mq_last_bytes[1] = b1;
	if (final) {
		close_say(line);
	} else {
		printf("%s", line);
	}
}

/* a widened request ended: at most one line per 10 s, from whichever thread finds it due */
static void
nat_mq_tick(void)
{
	uint64_t last = __atomic_load_n(&nat->mq_last_us, __ATOMIC_RELAXED), now = now_us();

	if (now - last < 10000000 || !ml_get_interrupts_enabled() ||
	    !__atomic_compare_exchange_n(&nat->mq_last_us, &last, now, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
		return;
	}
	nat_mq_line(false, last);
}

/* mq off for the rest of the boot (the first caller says why); commands already rung finish */
static void
nat_mq_trip(uint32_t why)
{
	static const char *const names[] = { "-", "a widened request failed", "a retry, timeout, UTRLCLR or reset happened while one ran",
	    "the start-up self-test", "CAP" };

	if (__atomic_exchange_n(&nat->mq_n, 0, __ATOMIC_ACQ_REL) == 0) {
		return;
	}
	nat->mq_why = why;
	say("mq: OFF for the rest of the boot: %s; wave requests take %u tags again, commands already rung finish\n", names[why],
	    NAT_WAVE_TAGS);
	if (ml_get_interrupts_enabled()) {
		nat_mq_line(false, nat->mq_last_us);
	}
}

/* a widened request is over (nat_rw_fua's wrapper) */
static void
nat_mq_done(bool write, const struct nat_mqs *st, int error, uint64_t trouble0)
{
	NAT_ADD(mq_cnt[write][0], 1);
	NAT_ADD(mq_cnt[write][1], st->cmds);
	NAT_ADD(mq_cnt[write][2], st->zc);
	NAT_ADD(mq_cnt[write][3], st->bytes);
	NAT_ADD(mq_rounds, st->rounds);
	NAT_ADD(mq_flight, st->flight);
	NAT_ADD(mq_fb[MQ_FB_UNREACH], st->unreach);
	if (st->max > nat->mq_max) {
		nat->mq_max = st->max;
	}
	if (error != 0 && closing) {
		NAT_ADD(mq_err, 1);     /* (the run is ending: refused, not a fault of the widening) */
	} else if (error != 0) {
		NAT_ADD(mq_err, 1);
		nat_mq_trip(MQ_WHY_ERROR);
	} else if (nat_mq_trouble() != trouble0) {
		nat_mq_trip(MQ_WHY_TROUBLE);
	}
	nat_mq_tick();
}

/*
 * S5: LUN 0 blocks [lba, lba + blocks) from (read) or to (write) kernel memory p, through tags 1..min(qd, cap) and their
 * bounce buffers, as many commands at once as there are free tags; 0 or EIO. Reads: READ(16) of up to 1 MB; writes:
 * WRITE(10) FUA of up to 512 KB (win_cmd: the S8-5 command, unchanged). The callers checked the range (the root: inside
 * the unit; the windows: win_armed and inside one window), and the whitelist judges every command again in its slot.
 * kit1: !fua (writes only) leaves FUA out of the WRITE(10): hakios_iceland_ufs_win_write_cached, sheng's cached write.
 */
static int
nat_rw(uint64_t lba, uint64_t blocks, uint8_t *p, bool write, uint32_t cap)
{
	return nat_rw_fua(lba, blocks, p, write, cap, true);
}

static int
nat_rw_core(uint64_t lba, uint64_t blocks, uint8_t *p, bool write, uint32_t cap, bool fua, struct nat_mqs *st)
{
	/* stor-1, iceufs_wave: 256 KiB commands, NAT_WAVE_TAGS of them a round (not for depth 1) */
	const bool wave = nat->wave != 0 && cap > 1 && blocks > NAT_WAVE;
	const uint32_t per = wave ? NAT_WAVE : write ? NAT_WCHUNK : NAT_RCHUNK;
	int error = 0;

	NAT_ADD(n_wave, wave);

	while (blocks > 0 && error == 0) {
		uint32_t tags[NAT_SLOTS], cnt[NAT_SLOTS], tries[NAT_SLOTS], rtries[NAT_SLOTS], n = 0, pending = 0, held = 0,
		    direct = 0, ticket;
		uint64_t at[NAT_SLOTS];
		uint8_t *mem[NAT_SLOTS];
		/* UP-ufsmq: st is NULL without iceufs_mq (then always NAT_WAVE_TAGS, as before); asked again each round */
		const uint32_t most = wave ? (st != NULL ? nat_mq_live() : NAT_WAVE_TAGS) : NAT_QD_MOST;

		lck_mtx_lock(&nat_mtx);
		ticket = nat->tk_next++;        /* kit1, iceufs_fifo: only the oldest taker takes free tags */
		while (n == 0 && !dead && !closing && nat_on && nat->rst_want == 0) {
			/* GAIN8 item 8: while a flush barrier is up (iceufs_q31) no tags are taken */
			if ((nat->fifo == 0 || ticket == nat->tk_serve) && nat->barrier == 0) {
				n = nat_take(&nat->busy, LESSER_U32(nat->qd, cap),
				    (uint32_t)LESSER_U64(nat_chunks(blocks, per), most), tags);
			}
			if (n == 0) {
				nat->n_fifo_waits += nat->fifo != 0 && ticket != nat->tk_serve;
				(void)lck_mtx_sleep(&nat_mtx, LCK_SLEEP_DEFAULT, (event_t)&nat_tag_event, THREAD_UNINT);
			}
		}
		if (nat->fifo != 0 && ticket == nat->tk_serve) {
			nat->tk_serve++;        /* the next taker's turn (a taker that left on dead / closing never comes back) */
			thread_wakeup((event_t)&nat_tag_event);
		}
		nat_qos_hold(nat->in_flight, nat->in_flight + n);       /* PERF1 item 8: iceufs_qos */
		nat->in_flight += n;
		nat->most = nat->in_flight > nat->most ? nat->in_flight : nat->most;
		lck_mtx_unlock(&nat_mtx);
		if (n == 0) {
			return EIO;     /* dead, closing, or the list handed back */
		}
		for (uint32_t i = 0; i < n; i++) {
			cnt[i] = nat_chunk(blocks, per);
			at[i] = lba;
			mem[i] = p;
			tries[i] = 0;
			rtries[i] = 0;
			lba += cnt[i];
			blocks -= cnt[i];
			p += (size_t)cnt[i] * BLOCK;
			held |= 1u << tags[i];
			pending |= 1u << i;
			/* kit1, iceufs_zc: the caller's memory itself when reachable, else the tag's bounce buffer as before */
			if (nat->zc != 0 && nat_reachable((vm_offset_t)mem[i], (size_t)cnt[i] * BLOCK)) {
				direct |= 1u << i;
			} else if (write) {
				memcpy((void *)nat->bounce[tags[i]], mem[i], (size_t)cnt[i] * BLOCK);
			}
		}
		while (pending != 0 && error == 0) {
			uint32_t mask = 0, done, cleared;
			bool aborted = false, round_rst = false;

			for (uint32_t i = 0; i < n; i++) {
				struct cmd c;
				const char *problem;

				if (!(pending & 1u << i)) {
					continue;
				}
				if (write) {
					win_cmd(&c, 0x2a, at[i], cnt[i], 0);
					if (!fua) {
						c.upiu[17] = 0;         /* kit1: the cached write, without FUA */
					}
				} else {
					nat_read16(&c, at[i], cnt[i]);
				}
				problem = nat_prepare(tags[i], &c, direct & 1u << i ? (vm_offset_t)mem[i] : nat->bounce[tags[i]]);
				if (problem == nat_noprdt && (direct & 1u << i)) {
					/* kit1: a page moved since nat_reachable looked: this command through the bounce buffer */
					direct &= ~(1u << i);
					NAT_ADD(n_bounced, 1);
					if (st != NULL) {
						st->unreach++;
					}
					if (write) {
						memcpy((void *)nat->bounce[tags[i]], mem[i], (size_t)cnt[i] * BLOCK);
					}
					problem = nat_prepare(tags[i], &c, nat->bounce[tags[i]]);
				}
				if (problem != NULL) {
					if (problem != nat_refused && said_fail++ < 8) {
						say("native: %s %llu+%u: %s\n", write ? "write" : "read", at[i], cnt[i], problem);
					}
					pending &= ~(1u << i);
					error = EIO;
					continue;
				}
				mask |= 1u << tags[i];
				tries[i]++;
			}
			if (mask == 0) {
				break;
			}
			NAT_ADD(n_cmds, (uint64_t)__builtin_popcount(mask));     /* (queued commands only: tag 0 counts in n_rung) */
			if (st != NULL) {
				uint32_t rung = (uint32_t)__builtin_popcount(mask);

				st->rounds++;
				st->flight += rung;
				st->max = rung > st->max ? rung : st->max;
			}
			if (write) {
				__atomic_fetch_add(&nat->wr_flight, __builtin_popcount(mask), __ATOMIC_RELAXED);
			}
			nat_ring_wait(mask, write ? nat->tmo_wr : nat->tmo_rd, &done, &cleared, &aborted);
			if (write) {
				__atomic_fetch_sub(&nat->wr_flight, __builtin_popcount(mask), __ATOMIC_RELAXED);
			}
			if (aborted) {
				round_rst = true;       /* taken back: nothing judged across the reset */
			} else for (uint32_t i = 0; i < n; i++) {
				uint32_t bit = 1u << tags[i];
				uint8_t response[64], ocs = 0;
				enum nat_end end;

				if (!(pending & 1u << i) || !(mask & bit)) {
					continue;
				}
				bzero(response, sizeof(response));
				if (done & bit) {
					ocs = nat_collect(tags[i], response);
				}
				end = nat_judge((done & bit) != 0, (cleared & bit) != 0, ocs, response[6], response[7],
				    response[32 + 2 + 2], write, tries[i]);
				if (end == NAT_DEAD) {
					if (nat->rst_on != 0 && nat->snap.taken) {
						round_rst = true;     /* S2: reset below, then this command is re-judged and re-rung */
						continue;
					}
					dead = true;            /* the slot is the controller's: the tag is never given back */
					held &= ~bit;
					pending &= ~(1u << i);
					error = EIO;
					say("native: tag %u stuck: UTRLCLR did not clear it; the path stops\n", tags[i]);
					continue;
				}
				if (end == NAT_OK) {
					NAT_ADD(n_zc, (direct & 1u << i) != 0);
					if (st != NULL) {
						st->cmds++;
						st->zc += (direct & 1u << i) != 0;
						st->bytes += (uint64_t)cnt[i] * BLOCK;
					}
					if (!write && (direct & 1u << i)) {
						nat_inval((vm_offset_t)mem[i], (size_t)cnt[i] * BLOCK);   /* kit1: read in place */
						NAT_ADD(n_rd, cnt[i]);
						__atomic_fetch_add(&n_read_bytes, (uint64_t)cnt[i] * BLOCK, __ATOMIC_RELAXED);
					} else if (!write) {
						nat_inval(nat->bounce[tags[i]], (size_t)cnt[i] * BLOCK);
						memcpy(mem[i], (const void *)nat->bounce[tags[i]], (size_t)cnt[i] * BLOCK);
						NAT_ADD(n_rd, cnt[i]);
						__atomic_fetch_add(&n_read_bytes, (uint64_t)cnt[i] * BLOCK, __ATOMIC_RELAXED);
					} else {
						NAT_ADD(n_wr, cnt[i]);
						NAT_ADD(wsince, cnt[i]);        /* GAIN8 item 8: for the close's flush */
						__atomic_fetch_add(&n_written, (uint64_t)cnt[i], __ATOMIC_RELAXED);
					}
					pending &= ~(1u << i);
				} else if (end == NAT_RETRY) {
					NAT_ADD(n_retries, 1);
				} else if (write && !(done & bit) && nat->rst_on != 0 && nat->snap.taken) {
					round_rst = true;     /* S2: a write's missed deadline now resets and re-rings (idempotent, above) */
				} else {
					if (said_fail++ < 8) {
						say("native: %s %llu+%u: %s, OCS %#x, status %#x, sense key %#x\n", write ? "write" : "read",
						    at[i], cnt[i], done & bit ? "error" : "timed out", ocs, response[7], response[32 + 2 + 2] & 0xf);
					}
					pending &= ~(1u << i);
					error = EIO;
				}
				nat_slot_reset(tags[i]);
			}
			if (round_rst && error == 0) {
				uint32_t rq = 0;

				if (!nat_recover()) {
					error = EIO;    /* the reset failed: dead, as before */
				} else {
					for (uint32_t i = 0; i < n; i++) {
						if ((pending & 1u << i) && (mask & 1u << tags[i])) {
							rq++;
							if (++rtries[i] >= UFS_RST_TRIES) {
								error = EIO;
							}
						}
					}
					if (error == 0) {
						printf("ufsrst: requeued %u\n", rq);
					}
				}
			}
		}
		lck_mtx_lock(&nat_mtx);
		nat_give(&nat->busy, held);
		nat_qos_hold(nat->in_flight, nat->in_flight - n);       /* PERF1 item 8: iceufs_qos */
		nat->in_flight -= n;
		thread_wakeup((event_t)&nat_tag_event);
		lck_mtx_unlock(&nat_mtx);
	}
	return error;
}

/*
 * The public door of the queue: nat_rw_core as it always was, unless iceufs_mq made this a widened request (a wave request, reads,
 * or writes with iceufs_mqw=1 that win_write_fua already checked and that the windows check again here), in which case it
 * is given an account, and any error or recovery event during it sets mq off for the rest of the boot.
 */
static int
nat_rw_fua(uint64_t lba, uint64_t blocks, uint8_t *p, bool write, uint32_t cap, bool fua)
{
	struct nat_mqs st;
	uint64_t trouble0;
	int error;

	if (__atomic_load_n(&nat->mq_n, __ATOMIC_RELAXED) == 0 || nat->wave == 0 || cap <= 1 || blocks <= NAT_WAVE ||
	    (write && (nat->mq_w == 0 || !win_armed || !win_inside(lba, blocks)))) {
		return nat_rw_core(lba, blocks, p, write, cap, fua, NULL);
	}
	bzero(&st, sizeof(st));
	trouble0 = nat_mq_trouble();
	error = nat_rw_core(lba, blocks, p, write, cap, fua, &st);
	nat_mq_done(write, &st, error, trouble0);
	return error;
}

/* a /dev read's chunk: the old 512 KB unless iceufs_mq is on, then as many wave commands as it keeps in flight (4 MB at most) */
static uint32_t
nat_mq_chunk(void)
{
	uint32_t n = nat != NULL && nat_on ? __atomic_load_n(&nat->mq_n, __ATOMIC_RELAXED) : 0, bytes;

	if (n == 0) {
		return BUF_SIZE;
	}
	bytes = n * NAT_SEG;
	return bytes < BUF_SIZE ? BUF_SIZE : bytes > (4u << 20) ? (4u << 20) : bytes;
}

/*
 * dev_read's way through the queue (iceufs_mq=N): bytes [off, off + len) of minor m straight into dst. 0: done; -1: not taken, the
 * caller reads the old way (tag 0, `buffer`, iceufs_mtx), which is also what an error here becomes (a read changes nothing).
 * Checked first, and counted by reason when one fails: whole blocks, dst on a 64-byte line (the per-command reachability
 * check, nat_reachable, then falls back to the tag's bounce buffer on its own), the range inside the partition (the GPT's
 * entry) and inside the unit, no icevar fence, no recovery, the path alive and not closing.
 */
static int
nat_mq_read(uint32_t m, uint64_t off, uint8_t *dst, uint64_t len)
{
	const struct part *p = &parts[m];
	uint64_t lba, nb;

	if (nat == NULL || nat->mq_want == 0) {
		return -1;
	}
	if (!nat_on || __atomic_load_n(&nat->mq_n, __ATOMIC_RELAXED) == 0 || dead || closing || rst_active() ||
	    icevar_mode != 0 || var.fence || dst == NULL || len == 0) {
		NAT_ADD(mq_fb[MQ_FB_OFF], 1);
		return -1;
	}
	if ((off & (BLOCK - 1)) != 0 || (len & (BLOCK - 1)) != 0 || ((uintptr_t)dst & 63) != 0) {
		NAT_ADD(mq_fb[MQ_FB_ALIGN], 1);
		return -1;
	}
	lba = off / BLOCK;
	nb = len / BLOCK;
	if (p->blocks == 0 || lba >= p->blocks || nb > p->blocks - lba || p->first >= lun_blocks || lba + nb > lun_blocks - p->first ||
	    nb > 0xffffffffULL) {
		NAT_ADD(mq_fb[MQ_FB_BOUNDS], 1);
		return -1;
	}
	if (nat_rw(p->first + lba, nb, dst, false, NAT_QD_MOST) != 0) {
		NAT_ADD(mq_err, 1);
		if (!closing) {
			nat_mq_trip(MQ_WHY_ERROR);
		}
		return -1;
	}
	__atomic_fetch_add(&n_dev_reads, 1, __ATOMIC_RELAXED);
	return 0;
}

/*
 * The start-up check of the widened path, read only, with mq_n already set to its value (nat_start, native self-test passed):
 * `ref` is the fnv of LUN 0 blocks 0..1023 as U-Boot's slot read them before the switch (mem and mem2 are NAT_TEST_BLOCKS blocks).
 * NULL when every comparison held.
 */
static const char *
nat_mq_selftest(uint8_t *mem, uint8_t *mem2, uint64_t ref)
{
	bzero(mem, (size_t)NAT_TEST_BLOCKS * BLOCK);
	bzero(mem2, (size_t)NAT_TEST_BLOCKS * BLOCK);
	if (nat_rw(0, NAT_TEST_BLOCKS, mem, false, 1) != 0 || fnv(mem, (size_t)NAT_TEST_BLOCKS * BLOCK) != ref) {
		return "the depth-1 read of blocks 0..1023 differs from U-Boot's";
	}
	if (nat_rw(0, NAT_TEST_BLOCKS, mem2, false, NAT_QD_MOST) != 0 || fnv(mem2, (size_t)NAT_TEST_BLOCKS * BLOCK) != ref) {
		return "the widened read of blocks 0..1023 differs from U-Boot's";
	}
	bzero(mem2, (size_t)NAT_TEST_BLOCKS * BLOCK);
	if (nat_rw(13, 700, mem2 + 64, false, NAT_QD_MOST) != 0 || memcmp(mem2 + 64, mem + 13 * (size_t)BLOCK, 700 * (size_t)BLOCK) != 0) {
		return "the widened read of 700 blocks from block 13 into an offset buffer differs";
	}
	return NULL;
}

/* S9 (156ub ah8_off): a read so the link is out of HIBERN8, U-Boot's AHIT back at once, TEST UNIT READY; iceufs_mtx held */
static void
nat_ah8_off(void)
{
	static const uint8_t tur[6] = { 0x00 };
	uint8_t response[64];
	struct cmd c;

	(void)read_blocks(0, 1);
	wr(hc + REG_AHIT, nat->ah8_saved);
	if (nat->ah8_cfg_on) {
		wr(hc + REG_AH8_CFG, nat->ah8_cfg);     /* PWR EL-P4: as found */
		(void)rd(hc + REG_AH8_CFG);             /* (read back: the Gunyah MMIO rule) */
		nat->ah8_cfg_on = false;
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	nat->ah8_on = false;
	make(&c, tur, 6, 0);
	(void)run(&c, response);
	wr(hc + REG_IS, rd(hc + REG_IS) & (IS_UHES | IS_UHXS) & ~nat->ah8_is_before);
}

/* one command through a queued tag that the whitelist must refuse before its doorbell: 1 when it was */
static uint32_t
nat_must_refuse(uint8_t op, uint8_t lun, uint64_t lba, uint32_t n)
{
	uint32_t tags[NAT_SLOTS], got;
	uint64_t cmds = nat->n_cmds, refused = n_refused;
	const char *problem = "no tag";
	struct cmd c;

	lck_mtx_lock(&nat_mtx);
	got = nat_take(&nat->busy, nat->qd, 1, tags);
	lck_mtx_unlock(&nat_mtx);
	if (got == 1) {
		win_cmd(&c, op, lba, n, lun);
		problem = nat_prepare(tags[0], &c, nat->bounce[tags[0]]);
		lck_mtx_lock(&nat_mtx);
		nat_give(&nat->busy, 1u << tags[0]);
		lck_mtx_unlock(&nat_mtx);
	}
	/* these refusals are the self-test's own, as win_refused's are (self_test counts only the probe's WRITE(10) as its one) */
	n_wtest_refused += n_refused - refused;
	return problem == nat_refused && nat->n_cmds == cmds ? 1 : 0;
}

/*
 * The self-test, before the root may read (nothing else uses the queue yet; the log may use tag 0). `mem` (4 MB) holds
 * LUN 0's blocks 0..1023 as U-Boot's slot read them before the switch (fnv `ref`). NULL when every check passed.
 */
static const char *
nat_selftest(uint8_t *mem, uint64_t ref, char *line, size_t size)
{
	const uint32_t total = win_armed ? 9 : 10;
	uint32_t refused, same = 0, past = 0, clr = 0;
	uint64_t r0 = nat->n_retries;
	const char *wtest = "-";
	uint8_t *one = mem + (size_t)(NAT_TEST_BLOCKS - 1) * BLOCK;

	/* reads: the same 4 MB through the queue (four commands at once) and through tag 0 */
	bzero(mem, (size_t)NAT_TEST_BLOCKS * BLOCK);
	same += nat_rw(0, NAT_TEST_BLOCKS, mem, false, NAT_QD_MOST) == 0 && fnv(mem, (size_t)NAT_TEST_BLOCKS * BLOCK) == ref;
	bzero(mem, (size_t)NAT_TEST_BLOCKS * BLOCK);
	for (uint32_t i = 0; i < NAT_TEST_BLOCKS / BUF_BLOCKS; i++) {
		lck_mtx_lock(&iceufs_mtx);
		if (read_blocks((uint64_t)i * BUF_BLOCKS, BUF_BLOCKS) == NULL) {
			memcpy(mem + (size_t)i * BUF_SIZE, (const void *)buffer, BUF_SIZE);
		}
		lck_mtx_unlock(&iceufs_mtx);
	}
	same += fnv(mem, (size_t)NAT_TEST_BLOCKS * BLOCK) == ref;
	/* the whitelist on the queue: win_selftest's nine, and its tenth (W_TEST) when the windows are not armed */
	refused = nat_must_refuse(0x2a, 0, W_DATA - 1, 1) + nat_must_refuse(0x8a, 0, W_END, 1) +
	    nat_must_refuse(0x2a, 0, W_LOG - 1, 2) + nat_must_refuse(0x2a, 0, 0, 1) + nat_must_refuse(0x2a, 0, U_FIRST + 1, 1) +
	    nat_must_refuse(0x2a, 1, W_TEST, 1) + nat_must_refuse(0x42, 0, W_TEST, 1) + nat_must_refuse(0x93, 0, W_TEST, 1) +
	    nat_must_refuse(0x04, 0, 0, 0) + (win_armed ? 0 : nat_must_refuse(0x2a, 0, W_TEST, 1));
	/* armed: W_TEST (the write self-test's scratch block) written through a queued tag, synchronised, read back (FUA) */
	if (win_armed) {
		uint8_t *p = mem + (size_t)(NAT_TEST_BLOCKS - 2) * BLOCK;

		var_pattern(p, mach_absolute_time(), W_TEST);
		wtest = nat_rw(W_TEST, 1, p, true, 1) != 0 ? "write failed" : NULL;
		lck_mtx_lock(&iceufs_mtx);
		if (wtest == NULL) {
			wtest = win_sync_locked();
		}
		if (wtest == NULL) {
			bzero((void *)buffer, BLOCK);
			wtest = read_blocks_fua(W_TEST, 1, true);
		}
		if (wtest == NULL) {
			wtest = memcmp((const void *)buffer, p, BLOCK) == 0 ? "same" : "NOT same";
		}
		lck_mtx_unlock(&iceufs_mtx);
	}
	/* S7 (155ub bench_s7): one block past the end must fail, not retried; UTRLCLR of an idle slot changes nothing */
	past = nat_rw(lun_blocks, 1, one, false, 1) == EIO && nat->n_retries == r0 && !dead;
	if (!(rd(hc + REG_UTRLDBR) & (1u << 31))) {
		uint32_t dbr0 = rd(hc + REG_UTRLDBR) & ~1u;

		wr(hc + REG_UTRLCLR, ~(1u << 31));
		__asm__ volatile ("dsb sy" ::: "memory");
		clr = (rd(hc + REG_UTRLDBR) & ~1u) == dbr0 && nat_rw(0, 1, one, false, 1) == 0 && memcmp(one, mem, BLOCK) == 0;
	}
	snprintf(line, size, "reads %u/2 same, %u/%u refused, write %s, past-end %s, clear %s", same, refused, total,
	    win_armed ? wtest : "-", past ? "ok" : "NOT", clr ? "ok" : "NOT");
	if (same != 2 || refused != total || (win_armed && strcmp(wtest, "same") != 0) || !past || !clr) {
		return "self-test";
	}
	return NULL;
}

/*
 * iceufs_native=2 (test only): the native path's speed, read only, from LUN 0 block 0 on: tag 0 (512 KB, one at a time:
 * today's shape), the queue at depth 1 and at 8 (1 MB commands, 4 MB a call), random 4 KB at depth 1.
 */
static void
nat_bench(uint8_t *mem)
{
	uint64_t span = lun_blocks - NAT_TEST_BLOCKS, rng = 0x150ab5eed1ce2026ULL, t0, us;
	int e = 0;

	t0 = now_us();
	for (uint32_t i = 0; i < 256 && e == 0; i++) {
		lck_mtx_lock(&iceufs_mtx);
		e = read_blocks((uint64_t)i * BUF_BLOCKS % span, BUF_BLOCKS) != NULL;
		lck_mtx_unlock(&iceufs_mtx);
	}
	us = now_us() - t0;
	say("nbench: tag 0 512K QD1: 128 MB %llu ms %llu MB/s %s\n", us / 1000, us ? (128ull << 20) / us : 0, e ? "ERR" : "");
	for (uint32_t k = 0; k < 2 && e == 0; k++) {
		uint32_t depth = k == 0 ? 1 : nat->qd, calls = k == 0 ? 32 : 128;

		t0 = now_us();
		for (uint32_t i = 0; i < calls && e == 0; i++) {
			e = nat_rw((uint64_t)(65536 + i * NAT_TEST_BLOCKS) % span, NAT_TEST_BLOCKS, mem, false, depth);
		}
		us = now_us() - t0;
		say("nbench: queue 1M QD%u: %u MB %llu ms %llu MB/s %s\n", depth, calls * 4, us / 1000,
		    us ? ((uint64_t)calls << 22) / us : 0, e ? "ERR" : "");
	}
	t0 = now_us();
	for (uint32_t i = 0; i < 2000 && e == 0; i++) {
		rng ^= rng << 13;
		rng ^= rng >> 7;
		rng ^= rng << 17;
		e = nat_rw(rng % span, 1, mem, false, 1);
	}
	us = now_us() - t0;
	say("nbench: random 4K QD1: 2000 %llu ms %llu IOPS %s; interrupts %llu, sleeps %llu, most in flight %u\n", us / 1000,
	    us ? 2000ull * 1000000 / us : 0, e ? "ERR" : "", nat->irq_attached ? gic_v3_spi_count(GIC_UFS_INTID) : 0,
	    nat->n_sleeps, nat->most);
}

/* everything of the native path given back after a failed start (iceufs_mtx not held); the path stays U-Boot's slot 0 */
static void
nat_back(void)
{
	const char *problem = NULL;

	if (nat->irq_attached) {
		nat->irq_use = false;
		gic_v3_spi_detach(GIC_UFS_INTID);
		nat->irq_attached = false;
	}
	lck_mtx_lock(&iceufs_mtx);
	if (nat->ah8_on) {
		nat_ah8_off();
	}
	if (nat_on) {
		problem = nat_list_set(false);
		if (problem != NULL) {
			dead = true;    /* the list base is neither ours for sure nor U-Boot's: nothing more is rung */
		}
	}
	lck_mtx_unlock(&iceufs_mtx);
	say("native: off; U-Boot's list base %#x:%#x %s%s\n", rd(hc + REG_UTRLBAU), rd(hc + REG_UTRLBA),
	    problem ? "NOT back: " : "back", problem ? problem : "");
}

/* iceufs_native=1: the switch, the interrupt, the self-test, auto-hibern8 (iceufs_mtx not held; before root_state 1) */
static void
nat_start(bool ownlist)
{
	uint32_t qd = 8, q31 = 0;       /* GAIN8 item 8: iceufs_q31=1 (built in) makes it 31 */
	uint32_t want = 0, irq = 1, ah8 = 1, bench = 0, spin_us = 200, wclist = 1, zc = 1, fifo = 1;
	uint32_t stor = 1, wave, tmo, aspin, wkeep, qos = 0, rst = 0;
	bool rst_word = false;
	vm_offset_t mem = 0, mem2 = 0;
	uint32_t mq = 0, mqw = 0, mq_eff = 0, cap_reg = 0, nutrs = 0;     /* UP-ufsmq */
	uint64_t ref;
	const char *problem = NULL;
	char line[120];
	struct nat *n;

	if (!PE_parse_boot_argn("iceufs_native", &want, sizeof(want)) || want == 0 || want > 2) {
		if (PE_parse_boot_argn("iceufs_mq", &mq, sizeof(mq)) && mq != 0) {
			say("native: iceufs_mq=%u needs iceufs_native=1: ignored\n", mq);
		}
		return;                 /* the default: nothing of the native path */
	}
	(void)PE_parse_boot_argn("iceufs_irq", &irq, sizeof(irq));
	(void)PE_parse_boot_argn("iceufs_ah8", &ah8, sizeof(ah8));
	/* kit1: sheng's extras (the block above struct nat's statics); each word's 0 is lane B's behaviour */
	(void)PE_parse_boot_argn("iceufs_spin_us", &spin_us, sizeof(spin_us));
	(void)PE_parse_boot_argn("iceufs_wclist", &wclist, sizeof(wclist));
	(void)PE_parse_boot_argn("iceufs_zc", &zc, sizeof(zc));
	(void)PE_parse_boot_argn("iceufs_fifo", &fifo, sizeof(fifo));
	spin_us = spin_us > 2000 ? 2000 : spin_us;
	/* stor-1: the transfer shape (the block below struct nat); icestor=0 is every word's 0, a word of its own wins */
	(void)PE_parse_boot_argn("icestor", &stor, sizeof(stor));
	wave = tmo = aspin = wkeep = stor != 0;
	(void)PE_parse_boot_argn("iceufs_wkeep", &wkeep, sizeof(wkeep));
	(void)PE_parse_boot_argn("iceufs_wave", &wave, sizeof(wave));
	(void)PE_parse_boot_argn("iceufs_tmo", &tmo, sizeof(tmo));
	(void)PE_parse_boot_argn("iceufs_aspin", &aspin, sizeof(aspin));
	(void)PE_parse_boot_argn("iceufs_qos", &qos, sizeof(qos));        /* PERF1 item 8 (built in =1) */
	(void)PE_parse_boot_argn("iceufs_q31", &q31, sizeof(q31));        /* GAIN8 item 8 (built in =1) */
	rst_word = PE_parse_boot_argn("iceufs_reset", &rst, sizeof(rst)) != false;    /* S2 (built in =1; =0 off) */
	(void)PE_parse_boot_argn("iceufs_mq", &mq, sizeof(mq));           /* UP-ufsmq (code default 0, not built in) */
	(void)PE_parse_boot_argn("iceufs_mqw", &mqw, sizeof(mqw));
	bench = want == 2;      /* (one word: the tablet test line has 8 bytes to spare) */
	if (ownlist || dead || closing || lun_blocks < 2 * NAT_TEST_BLOCKS) {
		say("native: not used (%s)\n", ownlist ? "iceufs_ownlist=1" : "the unit");
		return;
	}
	n = kalloc_data(sizeof(*n), Z_WAITOK | Z_ZERO);
	if (n == NULL || kmem_alloc(kernel_map, &mem, (vm_size_t)NAT_TEST_BLOCKS * BLOCK, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
	    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		problem = "no memory";
		goto out;
	}
	n->qd = qd;
	n->spin_us = spin_us;
	n->zc = zc;
	n->fifo = fifo;
	n->wave = wave;
	n->aspin = aspin;
	n->wkeep = wkeep;
	n->qos = qos == 1;
	n->tmo_rd = tmo != 0 ? 10000000 : 2000000;
	n->tmo_wr = tmo != 0 ? 30000000 : 2000000;
	n->size = round_page(NAT_LIST_BYTES);
	if (kmem_alloc_contig(kernel_map, &n->va, n->size, PAGE_MASK, 0, 0, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
	    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		n->va = 0;
		problem = "no list memory";
		goto out;
	}
	n->pa = kvtophys(n->va);
	for (vm_offset_t a = n->va; a < n->va + n->size; a += PAGE_SIZE) {
		if (n->pa == 0 || (n->pa & 0x3ff) != 0 || kvtophys(a) != n->pa + (a - n->va)) {
			problem = "the list memory is not one physical run";
			goto out;
		}
	}
	/*
	 * kit1, iceufs_wclist: the descriptors through a write-combined view of the list's first page. Its cached lines were
	 * zeroed by kmem and are cleaned to memory below (nat_clean) before the controller sees the list; from then on this
	 * driver writes and reads the descriptors only through the view, so no cached copy of them is ever dirty again.
	 */
	n->utrd = n->va;
	if (wclist != 0) {
		n->wc = ml_io_map_unmappable((vm_offset_t)n->pa, PAGE_SIZE, VM_WIMG_WCOMB);
		if (n->wc != 0) {
			n->utrd = n->wc;
		}
	}
	for (uint32_t t = 1; t <= (q31 == 1 ? NAT_QD_MOST : qd); t++) {
		if (kmem_alloc(kernel_map, &n->bounce[t], (vm_size_t)NAT_RCHUNK * BLOCK, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
		    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
			n->bounce[t] = 0;
			if (t > qd) {
				break;          /* GAIN8 item 8: the depth stays where the buffers stop (never below 8) */
			}
			problem = "no bounce memory";
			goto out;
		}
		qd = t > qd ? t : qd;
	}
	if (mq != 0) {
		/* UP-ufsmq: the slot count is the controller's (CAP.NUTRS + 1); tag 0 is run()'s, so tags 1..NUTRS are the queue's */
		cap_reg = rd(hc + REG_CAP);
		nutrs = cap_reg & 0x1f;
		n->mq_cap = cap_reg;
		if (nutrs >= 1 && nutrs < qd) {
			qd = nutrs;     /* the list this driver builds has 32 descriptors: never ring a tag the controller does not have */
		}
		mq_eff = nutrs == 0 ? 0 : LESSER_U32(LESSER_U32(mq, nutrs), LESSER_U32(qd, (qd + 1) / 2));
	}
	n->qd = qd;
	n->q31 = q31 == 1;
	n->rst_on = (rst == 1);
	n->mq_want = mq;
	n->mq_w = mqw == 1;
	/* the reference: LUN 0 blocks 0..1023 through U-Boot's slot, before the switch */
	for (uint32_t i = 0; i < NAT_TEST_BLOCKS / BUF_BLOCKS && problem == NULL; i++) {
		lck_mtx_lock(&iceufs_mtx);
		problem = read_blocks((uint64_t)i * BUF_BLOCKS, BUF_BLOCKS);
		if (problem == NULL) {
			memcpy((void *)(mem + (vm_offset_t)i * BUF_SIZE), (const void *)buffer, BUF_SIZE);
		}
		lck_mtx_unlock(&iceufs_mtx);
	}
	if (problem != NULL) {
		goto out;
	}
	ref = fnv((const uint8_t *)mem, (size_t)NAT_TEST_BLOCKS * BLOCK);
	nat_clean(n->va, n->size);
	nat = n;
	lck_mtx_lock(&iceufs_mtx);
	n->uboot_lo = rd(hc + REG_UTRLBA);
	n->uboot_hi = rd(hc + REG_UTRLBAU);
	problem = nat_list_set(true);
	lck_mtx_unlock(&iceufs_mtx);
	if (problem != NULL) {
		goto out;
	}
	if (irq != 0 && hc_pa == UFSHC_PHYS) {
		if (rd(hc + REG_IS) & IS_UTRCS) {
			wr(hc + REG_IS, IS_UTRCS);      /* (the polled commands' last completion: ours to clear now) */
		}
		n->irq_use = true;
		if (gic_v3_spi_attach(GIC_UFS_INTID, false, nat_irq, NULL) == KERN_SUCCESS) {
			n->irq_attached = true;
		} else {
			n->irq_use = false;
		}
	}
	problem = nat_selftest((uint8_t *)mem, ref, line, sizeof(line));
	if (n->irq_attached && (n->n_irq_done == 0 || n->irq_masked)) {
		/* no completion came by the line (or another IS bit gave it up): polled from here on */
		n->irq_use = false;
		gic_v3_spi_detach(GIC_UFS_INTID);
		n->irq_attached = false;
	}
	if (problem == NULL && ah8 != 0 && n->irq_attached && (rd(hc + REG_CAP) & (1u << 23))) {
		lck_mtx_lock(&iceufs_mtx);
		n->ah8_saved = rd(hc + REG_AHIT);
		n->ah8_is_before = rd(hc + REG_IS);
		n->ah8_on = true;
		wr(hc + REG_AHIT, NAT_AHIT);
		if (ah8 == 2) {                 /* PWR EL-P4: the clock requests drop in auto-hibern8 */
			n->ah8_cfg = rd(hc + REG_AH8_CFG);
			n->ah8_cfg_on = true;
			wr(hc + REG_AH8_CFG, n->ah8_cfg | AH8_CLK_REQ);
		}
		__asm__ volatile ("dsb sy" ::: "memory");
		lck_mtx_unlock(&iceufs_mtx);
		if (n->ah8_cfg_on) {
			say("native: iceufs_ah8=2: AH8_CFG %#x -> %#x\n", n->ah8_cfg, rd(hc + REG_AH8_CFG));
		}
	}
	if (problem == NULL && n->rst_on != 0) {
		/* S2: snapshot the link as bring-up left it (after the self-test, AH8 as it now stands) */
		struct ufsrst_port port = { NULL, rst_rd, rst_wr, rst_delay_us, rst_sleep_ms, rst_wait_reg,
		    rst_uic, rst_start_queue, rst_nop, rst_query, rst_scsi, rst_failed };

		lck_mtx_lock(&iceufs_mtx);
		ufsrst_take(&port, &n->snap);
		n->ahit_saved = n->ah8_on ? n->ah8_saved : rd(hc + REG_AHIT);
		lck_mtx_unlock(&iceufs_mtx);
		printf("ufsrst: ON (iceufs_reset=1)\n");
		printf("ufsrst: snapshot vendor %u/%u local %u/%u peer %u/%u\n", UFS_RST_VENDORS, UFS_RST_VENDORS,
		    __builtin_popcount(n->snap.local_ok), UFS_RST_LOCALS, __builtin_popcount(n->snap.peer_ok),
		    UFS_RST_PEERS);
	} else if (problem == NULL && rst_word) {
		printf("ufsrst: OFF (iceufs_reset=0)\n");
	}
	if (problem == NULL && mq != 0) {
		/* UP-ufsmq: read only; mq_n is set for the self-test and goes back to 0 if it fails (the path is then as without the word) */
		const char *mqp = mq_eff == 0 ? "CAP.NUTRS leaves no queued slot" : "no memory for the check";

		if (mq_eff != 0 && kmem_alloc(kernel_map, &mem2, (vm_size_t)NAT_TEST_BLOCKS * BLOCK, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
		    VM_KERN_MEMORY_IOKIT) == KERN_SUCCESS) {
			n->mq_n = mq_eff;
			mqp = nat_mq_selftest((uint8_t *)mem, (uint8_t *)mem2, ref);
			if (mqp != NULL) {
				n->mq_n = 0;
			}
		}
		if (mqp != NULL) {
			n->mq_why = mq_eff == 0 ? MQ_WHY_CAP : MQ_WHY_SELFTEST;
		}
		bzero(n->mq_cnt, sizeof(n->mq_cnt));    /* the check's reads are not the run's */
		n->mq_rounds = n->mq_flight = n->mq_err = 0;
		n->mq_max = 0;
		bzero(n->mq_fb, sizeof(n->mq_fb));
		n->mq_last_us = now_us();
		say("native: mq: iceufs_mq=%u iceufs_mqw=%u: CAP %#x NUTRS %u (%u slots: tag 0 is run()'s and carries every query / NOP OUT / "
		    "reset command, tags 1..%u are the queue's, no task management, no other slot reserved), N clamped to %u: %s\n", mq, mqw,
		    cap_reg, nutrs, nutrs + 1, qd, mq_eff, mqp == NULL ? "ON, self-test PASS (reads only unless iceufs_mqw=1)" : mqp);
	}
	say("native: %s: %s; list %#llx (U-Boot's %#x:%#x), tags 1..%u, interrupt %s (%llu), AHIT %#x\n",
	    problem ? "self-test FAIL" : "ON, self-test PASS", line, n->pa, n->uboot_hi, n->uboot_lo, qd,
	    n->irq_attached ? "SPI 265" : "polled", n->n_irq_done, rd(hc + REG_AHIT));
	say("native: kit1: descriptors %s, spin %u us (spun %llu), zero-copy %s (%llu commands, %llu bounced), FIFO %s\n",
	    n->wc != 0 ? "write-combined" : wclist != 0 ? "cached (no WC view)" : "cached", n->spin_us, n->n_spun,
	    n->zc ? "on" : "off", n->n_zc, n->n_bounced, n->fifo ? "on" : "off");
	say("native: stor: wave %u (%llu), deadlines %u/%u s, aspin %u, wkeep %u\n", n->wave, n->n_wave, n->tmo_rd / 1000000,
	    n->tmo_wr / 1000000, n->aspin, n->wkeep);
	say("native: qos: iceufs_qos=%u: %s (%llu hold spells so far)\n", n->qos, n->qos ? "no core retention while commands are "
	    "in flight (idle hold bit 0x2)" : "off, the idle path as before", n->n_qos);
	say("native: q31: iceufs_q31=%u: tags 1..%u, flush barrier %s, close flush %s\n", q31, qd, n->q31 ? "on" : "off",
	    n->q31 ? "on" : "off");
	if (problem == NULL && bench != 0) {
		nat_bench((uint8_t *)mem);
	}
out:
	if (problem != NULL && n != NULL) {
		if (nat == n) {
			nat_back();
		} else {
			say("native: not used (%s)\n", problem);
		}
		if (!nat_on && !dead) {
			for (uint32_t t = 1; t <= NAT_QD_MOST; t++) {
				if (n->bounce[t] != 0) {
					kmem_free(kernel_map, n->bounce[t], (vm_size_t)NAT_RCHUNK * BLOCK);
				}
			}
			if (n->wc != 0) {
				ml_io_unmap(n->wc, PAGE_SIZE);  /* kit1: the view goes before the page it shows */
				n->wc = 0;
			}
			if (n->va != 0) {
				kmem_free(kernel_map, n->va, n->size);
			}
			if (nat != n) {
				kfree_data(n, sizeof(*n));
			}
		}
	}
	if (mem != 0) {
		kmem_free(kernel_map, mem, (vm_size_t)NAT_TEST_BLOCKS * BLOCK);
	}
	if (mem2 != 0) {
		kmem_free(kernel_map, mem2, (vm_size_t)NAT_TEST_BLOCKS * BLOCK);
	}
}

/* at the close (close_now: closing set, the commands waited for): polled, AHIT, the line masked, U-Boot's list base back */
static void
nat_close(void)
{
	const char *problem;
	char line[112];

	nat->irq_use = false;
	if (nat->ah8_on) {
		wr(hc + REG_AHIT, nat->ah8_saved);      /* (156ub: best effort; without the lock no read is made first) */
		if (nat->ah8_cfg_on) {
			wr(hc + REG_AH8_CFG, nat->ah8_cfg);     /* PWR EL-P4: as found */
			nat->ah8_cfg_on = false;
		}
		nat->ah8_on = false;
	}
	if (nat->irq_attached) {
		gic_v3_spi_mask(GIC_UFS_INTID);         /* (no detach here: it may wait; this may be a panic) */
	}
	problem = nat_list_set(false);
	if (problem != NULL) {
		wr(hc + REG_UTRLRSR, 0);
		__asm__ volatile ("dsb sy" ::: "memory");
		wr(hc + REG_UTRLBA, nat->uboot_lo);
		wr(hc + REG_UTRLBAU, nat->uboot_hi);
		__asm__ volatile ("dsb sy" ::: "memory");
		wr(hc + REG_UTRLRSR, 1);
		__asm__ volatile ("dsb sy" ::: "memory");
		nat_on = false;
	}
	snprintf(line, sizeof(line), "iceufs: closing: native off, U-Boot's list base %#x:%#x back (%s); %llu cmds\n",
	    rd(hc + REG_UTRLBAU), rd(hc + REG_UTRLBA), problem ? problem : "clean", nat->n_cmds);
	close_say(line);
	if (nat->mq_want != 0) {
		nat_mq_line(true, nat->mq_last_us);     /* UP-ufsmq: the final counter line */
	}
}

static unsigned tur_tries = 5;  /* TEST UNIT READY tries, 20 ms apart; 150 when the root's wait started the thread (P123-90) */

/* stages 2 and 3 (iceufs_mtx held); true if the unit may be offered as a device */
static bool
probe(uint32_t stage, uint32_t mb)
{
	static const uint8_t tur[6] = { 0x00 }, inquiry[6] = { 0x12, 0, 0, 0, 36, 0 }, cap10[10] = { 0x25 };
	static const uint8_t cap16[16] = { 0x9e, 0x10, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 32, 0, 0 };
	static const uint8_t bad_write[10] = { 0x2a };  /* WRITE(10): must be refused */
	uint8_t response[64];
	const char *problem;
	char vendor[29];
	struct cmd c;
	uint32_t block_size = 0;

	make(&c, bad_write, 10, 0);
	problem = run(&c, response);
	say("whitelist self-test, WRITE(10): %s\n", problem ? problem : "NOT REFUSED (!)");
	if (problem == NULL) {
		return false;
	}
	wake_if_asleep();
	make(&c, tur, 6, 0);
	{
		unsigned tries;

		for (tries = 1; tries <= tur_tries; tries++) {  /* (a unit attention is reported once, then cleared) */
			problem = run(&c, response);
			if (problem == NULL || dead) {
				break;
			}
			delay_for_interval(20, NSEC_PER_MSEC);
		}
		say("TEST UNIT READY: %s\n", problem ? problem : tries > 1 ? "ok (retried)" : "ok");
		run_us = 2000000;       /* D1: the unit has answered (or not): every later command has 2 s */
	}
	make(&c, inquiry, 6, 36);
	problem = run(&c, response);
	bzero(vendor, sizeof(vendor));
	if (problem == NULL) {
		memcpy(vendor, (void *)(buffer + 8), 28);
	}
	say("INQUIRY: %s \"%s\"\n", problem ? problem : "ok", vendor);
	make(&c, cap10, 10, 8);
	problem = run(&c, response);
	if (problem == NULL) {
		const uint8_t *b = (const uint8_t *)buffer;

		say("READ CAPACITY(10): last block %u, block size %u\n", b[0] << 24 | b[1] << 16 | b[2] << 8 | b[3],
		    b[4] << 24 | b[5] << 16 | b[6] << 8 | b[7]);
	} else {
		say("READ CAPACITY(10): %s\n", problem);
	}
	make(&c, cap16, 16, 32);
	{
		/* D1 (iceufs_late bit 1): READ CAPACITY(16) as patient as TEST UNIT READY; without the bit one try, as before */
		const unsigned most = (ufs_late & 1) ? tur_tries : 1;
		unsigned tries;

		for (tries = 1; tries <= most; tries++) {
			problem = run(&c, response);
			if (problem == NULL || dead) {
				break;
			}
			delay_for_interval(20, NSEC_PER_MSEC);
		}
		if (problem == NULL && tries > 1) {
			say("READ CAPACITY(16): answered at try %u (iceufs_late)\n", tries);
		}
	}
	if (problem == NULL) {
		const uint8_t *b = (const uint8_t *)buffer;
		uint64_t last = 0;

		for (int i = 0; i < 8; i++) {
			last = last << 8 | b[i];
		}
		block_size = (uint32_t)b[8] << 24 | b[9] << 16 | b[10] << 8 | b[11];
		say("READ CAPACITY(16): last block %llu, block size %u (%llu MB)\n", last, block_size,
		    (last + 1) * BLOCK >> 20);
		if (block_size == BLOCK) {
			lun_blocks = last + 1;
		}
	} else {
		say("READ CAPACITY(16): %s\n", problem);
	}
	if (stage < 3) {
		return false;
	}
	problem = read_blocks(0, 2);
	if (problem != NULL) {
		say("READ(16) blocks 0-1: %s\n", problem);
		return false;
	}
	{
		const uint8_t *g = (const uint8_t *)buffer + BLOCK;

		say("block 1: \"%.8s\", revision %#x, header size %u, %llu partition entries of %u bytes\n", (const char *)g,
		    g[8] | g[9] << 8 | g[10] << 16 | (uint32_t)g[11] << 24, g[12] | g[13] << 8,
		    (unsigned long long)(g[80] | g[81] << 8 | g[82] << 16 | (uint32_t)g[83] << 24), g[84] | g[85] << 8);
	}
	{
		uint64_t t0 = now_us(), sum = 0, us;
		uint32_t chunks = mb * 2;

		for (uint32_t i = 0; i < chunks; i++) {
			problem = read_blocks((uint64_t)i * BUF_BLOCKS, BUF_BLOCKS);
			if (problem != NULL) {
				say("read %u of %u: %s\n", i, chunks, problem);
				return false;
			}
			for (uint32_t w = 0; w < BUF_SIZE / 8; w += 512) {
				sum += ((const uint64_t *)buffer)[w] * (w + 1);
			}
		}
		us = now_us() - t0;
		say("%u MB from block 0 in %llu ms (%llu MB/s), sample sum %#llx\n", mb, us / 1000,
		    us ? (uint64_t)mb * 1000000 / us : 0, sum);
	}
	if (lun_blocks == 0) {
		say("no capacity in %u-byte blocks: no device\n", BLOCK);
		return false;
	}
	return true;
}

/*
 * iceufs_sha=FIRST:COUNT[,FIRST:COUNT...] (at most 12 ranges, 4096-byte blocks of LUN 0; S8-4 checks all 10 of W1's
 * manifest ranges this way): the SHA-256 of each range as
 * this path reads it, for comparison with the same range read by Fedora (dd if=/dev/sda bs=4096 skip=FIRST
 * count=COUNT | sha256sum) or with a range of mk-userdata.py's manifest. Read only, like everything here. Line
 * "iceufs: sha256 LUN 0 blocks FIRST+COUNT ...".
 */
static void
sha_ranges(void)
{
	char arg[384];
	const char *s = arg;
	unsigned n = 0;

	if (!PE_parse_boot_arg_str("iceufs_sha", arg, sizeof(arg))) {
		return;
	}
	while (*s != 0 && n < 12) {
		uint64_t first = 0, count = 0, t0, done = 0;
		uint8_t digest[SHA256_DIGEST_LENGTH];
		char hex[2 * SHA256_DIGEST_LENGTH + 1];
		const char *problem = NULL;
		SHA256_CTX ctx;

		while (*s >= '0' && *s <= '9') {
			first = first * 10 + (uint64_t)(*s++ - '0');
		}
		if (*s++ != ':') {
			say("iceufs_sha: \"%s\" is not FIRST:COUNT[,...]: stopped\n", arg);
			return;
		}
		while (*s >= '0' && *s <= '9') {
			count = count * 10 + (uint64_t)(*s++ - '0');
		}
		if (*s == ',') {
			s++;
		} else if (*s != 0) {
			say("iceufs_sha: \"%s\" is not FIRST:COUNT[,...]: stopped\n", arg);
			return;
		}
		n++;
		if (count == 0 || first >= lun_blocks || count > lun_blocks - first) {
			say("sha256 LUN 0 blocks %llu+%llu: outside the unit\n", first, count);
			continue;
		}
		SHA256_Init(&ctx);
		t0 = now_us();
		while (done < count && problem == NULL) {
			uint32_t nb = (uint32_t)LESSER_U64(count - done, BUF_BLOCKS);

			lck_mtx_lock(&iceufs_mtx);
			problem = read_blocks(first + done, nb);
			if (problem == NULL) {
				SHA256_Update(&ctx, (const void *)buffer, (size_t)nb * BLOCK);
			}
			lck_mtx_unlock(&iceufs_mtx);
			done += nb;
		}
		if (problem != NULL) {
			say("sha256 LUN 0 blocks %llu+%llu: %s\n", first, count, problem);
			continue;
		}
		SHA256_Final(digest, &ctx);
		for (unsigned i = 0; i < SHA256_DIGEST_LENGTH; i++) {
			snprintf(hex + 2 * i, 3, "%02x", digest[i]);
		}
		t0 = now_us() - t0;
		say("sha256 LUN 0 blocks %llu+%llu (%llu MB, %llu ms, %llu MB/s): %s\n", first, count, count * BLOCK >> 20,
		    t0 / 1000, t0 ? (count * BLOCK >> 20) * 1000000 / t0 : 0, hex);
	}
}

/*
 * INST18W3 K12, boot-arg iceufs_coh=1 (code default 0; a PROBE ONLY, RAM boots only: nothing changes how any read or write
 * is done, the SMMU is not touched). Plan survey/pr-port-2026-12-18 K12. Sheng's way first: ShengUfs 4138a899 (rponeawa,
 * BSD-2-Clause-Patent) maps the UFS stream WB-IS through its own SMMU context bank, then proves coherence with a 3-round
 * read-only probe of LBA 1: a 4 KiB data page filled 0x5A / 0xA5 / 0x3C and left DIRTY in the CPU cache, READ of LBA 1 into
 * it with no data-cache maintenance on that page (e4bff387: the descriptors are still maintained), then compared with the
 * block as read normally; a stale fill = the stream does not snoop. Adapted: on SM8850 GR1 / the context banks abort from
 * EL1 and this driver never writes the SMMU, so sheng's map cannot be made; the stream runs as U-Boot / the ADT left it
 * (iceufs_smmu=1's census says how: SMR / S2CR of SID 0x60; the DT marks it dma-coherent). Only the probe is taken, on
 * tag 0 of our list (iceufs_native=1) into `buffer`, iceufs_mtx held for all of it (nothing else uses `buffer` then): the
 * reference read (normal maintenance), then 3 rounds (fill, the read with coh_skip set: nat_prepare / nat_run0 skip only
 * that data page's dc civac), compare, then the page invalidated (dc civac) as after any read. The buffer is ours for the
 * whole boot (e4bff387's "do not free a page an abandoned command may write" holds). Lines "iceufs: coh: round R: ..." and
 * "iceufs: coh: snoop proof N/3 ...". Whether the per-read maintenance could go is a later item: K12 ships only on 3/3.
 */
static TUNABLE(uint32_t, iceufs_coh, "iceufs_coh", 0);

static void
coh_probe(void)
{
	static const uint8_t fill[3] = { 0x5a, 0xa5, 0x3c };
	uint8_t *ref;
	const char *problem;
	uint32_t pass = 0;

	if (iceufs_coh != 1) {
		return;
	}
	if (!nat_on || nat == NULL || lun_blocks < 2) {
		say("coh: needs the native path (iceufs_native=1): not run\n");
		return;
	}
	ref = kalloc_data(BLOCK, Z_WAITOK);
	if (ref == NULL) {
		return;
	}
	lck_mtx_lock(&iceufs_mtx);
	problem = read_blocks(1, 1);
	if (problem == NULL) {
		memcpy(ref, (const void *)buffer, BLOCK);
	}
	for (uint32_t r = 0; r < 3 && problem == NULL; r++) {
		uint32_t same = 0, stale = 0, differ = 0;

		memset((void *)buffer, fill[r], BLOCK);         /* dirty in the cache: no clean, no invalidate */
		coh_skip = true;
		problem = read_blocks(1, 1);
		coh_skip = false;
		for (uint32_t i = 0; i < BLOCK && problem == NULL; i++) {
			uint8_t b = ((const volatile uint8_t *)buffer)[i];

			same += b == ref[i];
			stale += b != ref[i] && b == fill[r];
			differ += b != ref[i] && b != fill[r];
		}
		nat_inval(buffer, BLOCK);                       /* as after any read: the page as the device wrote it */
		if (problem == NULL) {
			pass += same == BLOCK;
			say("coh: round %u: fill %#x: %u/%u bytes as the device wrote them, %u still the fill, %u other\n", r + 1,
			    fill[r], same, BLOCK, stale, differ);
		}
	}
	lck_mtx_unlock(&iceufs_mtx);
	kfree_data(ref, BLOCK);
	if (problem != NULL) {
		say("coh: LBA 1: %s: no verdict\n", problem);
		return;
	}
	say("coh: snoop proof %u/3 rounds: %s (read only, the SMMU untouched)\n", pass, pass == 3 ?
	    "SNOOPS: the stream's writes reached a dirty cached page" : "NOT COHERENT: the per-read maintenance stays");
}

/* iceufs_ownlist=1: the list into a page of the kernel's (see own_va); true when the controller runs it */
static volatile bool own_moved;

static bool
own_list(void)
{
	vm_size_t size = round_page(OWN_UCD + UCD_SIZE);

	if (rd(hc + REG_UTRLDBR) != 0) {
		say("ownlist: a request is rung: the list is not moved\n");
		return false;
	}
	if (kmem_alloc(kernel_map, &own_va, size, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		own_va = 0;
		return false;
	}
	own_pa = kvtophys(own_va);
	if (own_pa == 0 || (own_pa & 0x3ff) != 0 ||
	    kvtophys(own_va + OWN_UCD + UCD_SIZE - 1) != own_pa + OWN_UCD + UCD_SIZE - 1) {
		say("ownlist: the page is not one physical run: the list is not moved\n");
		kmem_free(kernel_map, own_va, size);
		own_va = 0;
		return false;
	}
	utrd = own_va;
	utrd_pa = own_pa;
	ucd = own_va + OWN_UCD;
	ucd_pa = own_pa + OWN_UCD;
	/* slot 0 in U-Boot's layout (ufs-uclass.c): the command descriptor; response at +128 dw, 128 dw; PRDT at +256 dw */
	wr(utrd + 16, (uint32_t)ucd_pa);
	wr(utrd + 20, (uint32_t)(ucd_pa >> 32));
	wr(utrd + 24, (UCD_RESP / 4) << 16 | (512 / 4));
	wr(utrd + 28, (UCD_PRDT / 4) << 16);
	desc_sync();
	uboot_utrlba = rd(hc + REG_UTRLBA);
	uboot_utrlbau = rd(hc + REG_UTRLBAU);
	wr(hc + REG_UTRLRSR, 0);                /* the base may change only with the list stopped */
	__asm__ volatile ("dsb sy" ::: "memory");
	own_moved = true;
	wr(hc + REG_UTRLBA, (uint32_t)own_pa);
	wr(hc + REG_UTRLBAU, (uint32_t)(own_pa >> 32));
	__asm__ volatile ("dsb sy" ::: "memory");
	wr(hc + REG_UTRLRSR, 1);
	__asm__ volatile ("dsb sy" ::: "memory");
	say("ownlist: the list at %#llx (U-Boot's %#x:%#x), command descriptor %#llx; UTRLBA %#x:%#x, RSR %#x, HCS %#x\n",
	    own_pa, uboot_utrlbau, uboot_utrlba, ucd_pa, rd(hc + REG_UTRLBAU), rd(hc + REG_UTRLBA), rd(hc + REG_UTRLRSR),
	    rd(hc + REG_HCS));
	if (!(rd(hc + REG_UTRLRSR) & 1) || !(rd(hc + REG_HCS) & HCS_UTRLRDY) ||
	    ((uint64_t)rd(hc + REG_UTRLBAU) << 32 | (rd(hc + REG_UTRLBA) & ~0x3ffu)) != own_pa) {
		say("ownlist: the list did not start again at our page: not used\n");
		return false;
	}
	return true;
}

/*
 * Where this driver's DMA goes (always said), and with iceufs_smmu=1, on the Pad's controller only, how the apps SMMU
 * routes the UFS's stream: kaanapali.dtsi ufs_mem_hc has iommus = <&apps_smmu 0x60 0x0> and dma-coherent. The
 * controller reads U-Boot's list and command descriptor (outside the kernel's memory, checked above) and writes
 * every read's data into `buffer`, 512 KB of the kernel's (kmem_alloc, one PRDT entry per 4 KB page): the root's reads
 * (NativeIcelandUfs: the vroot tables and every page-in) and iceufs_sha all land there and are copied out by the CPU.
 * Nothing else is a DMA target. S8-2 read through this same buffer on the tablet, so stream 0x60 reached it there.
 *
 * The census reads only Global Register Space 0 (sCR0 0x0, ID0 0x20, SMR n 0x800 + 4n, S2CR n 0xc00 + 4n; arm-smmu.h),
 * as Linux's arm-smmu-qcom.c qcom_smmu_cfg_probe does at every Fedora boot on this SoC and as our adsp smmu_survey
 * (hakios_iceland_adsp.c:3155) did; never GR1 or a context bank (on SM8850, GR1 aborts from EL1: the S8 survey,
 * NativeUfs-myron SmmuTakeover.h:106-112), and nothing is written (survey row 1: never write the SMMU).
 */
#define APPS_SMMU_PHYS          0x15000000UL
#define UFS_STREAM              0x60u

static const char *
memory_kind(uint64_t pa)
{
	if (pa >= gPhysBase && pa < (uint64_t)gPhysBase + gPhysSize) {
		return "window";
	}
	return pmap_valid_page((ppnum_t)atop_64(pa)) ? "adopted" : "NOT ours";
}

static void
dma_census(void)
{
	char line[400];
	int at = 0;
	uint32_t runs = 0, smmu = 0;
	uint64_t start = kvtophys(buffer), prev = start;

	for (vm_offset_t va = buffer + PAGE_SIZE; va <= buffer + BUF_SIZE; va += PAGE_SIZE) {
		uint64_t pa = va < buffer + BUF_SIZE ? kvtophys(va) : 0;

		if (pa != prev + PAGE_SIZE) {
			runs++;
			if (at < (int)sizeof(line) - 60) {
				at += snprintf(line + at, sizeof(line) - (size_t)at, " %#llx+%#llx %s", start, prev + PAGE_SIZE - start,
				    memory_kind(start));
			}
			start = pa;
		}
		prev = pa;
	}
	/* (short lines: the kernel's __TEXT must fit the collection's hole) "list" / "ucd": U-Boot's, outside our memory */
	say("DMA: buffer in %u runs:%s; list %#llx ucd %#llx\n", runs, line, utrd_pa, ucd_pa);
	if (!PE_parse_boot_argn("iceufs_smmu", &smmu, sizeof(smmu)) || smmu == 0) {
		return;
	}
	if (hc_pa != UFSHC_PHYS) {
		say("smmu: %s\n", "not with iceufs_hc");
		return;
	}
	{
		vm_offset_t gr0 = ml_io_map(APPS_SMMU_PHYS, 0x1000);    /* GR0 only: SMR 0x800.., S2CR 0xc00.. (128 each) */
		uint32_t scr0, id0, nsmr, matches = 0;

		if (gr0 == 0) {
			return;
		}
		scr0 = rd(gr0);
		id0 = rd(gr0 + 0x20);
		nsmr = id0 & 0xff;
		/* sCR0 bit 0 CLIENTPD (all bypass), bit 10 USFCFG (an unmatched stream faults); ID0[7:0] the SMR count */
		say("smmu: GR0 sCR0 %#x ID0 %#x (read only)\n", scr0, id0);
		for (uint32_t n = 0; n < nsmr && n < 128; n++) {
			uint32_t smr = rd(gr0 + 0x800 + 4 * n), id = smr & 0x7fff, mask = (smr >> 16) & 0x7fff;

			if (!(smr >> 31) || ((UFS_STREAM ^ id) & ~mask & 0x7fff) != 0) {
				continue;
			}
			matches++;
			/* S2CR[17:16] TYPE: 0 translate (bank S2CR[7:0], not read: GR1 and the banks are left alone), 1 bypass, 2 fault */
			say("smmu: SID %#x: SMR %u %#x S2CR %#x\n", UFS_STREAM, n, smr, rd(gr0 + 0xc00 + 4 * n));
		}
		say("smmu: SID %#x: %u SMRs\n", UFS_STREAM, matches);
	}
}

static void iceufs_run(uint32_t stage, bool by_root);

#define ICEUFS_BY_ROOT          0x100u  /* the thread parameter's flag: started by the root's wait (hakios_iceland_ufs_root_wait) */

static void
iceufs_thread(void *parameter, __unused wait_result_t result)
{
	uint32_t param = (uint32_t)(uintptr_t)parameter;

	iceufs_run(param & 0xff, (param & ICEUFS_BY_ROOT) != 0);
	if (root_state == 0) {
		root_state = -1;
		__asm__ volatile ("dmb sy" ::: "memory");
	}
}

static void
iceufs_run(uint32_t stage, bool by_root)
{
	const uint32_t mb = 64;
	uint32_t cfg, ownlist = 0, startwait = 0;
	bool device, poll;

	/*
	 * P123-90: the 3 s wait that used to open this thread came with the first survey, which ran after the system was up.
	 * Started by the root's wait, the whole start is waiting for it (the system disk is on this unit), so there the thread
	 * looks at the controller every 20 ms (below) and goes on as soon as U-Boot's controller and list are running, 3 s at
	 * most. iceufs_startwait=N (N > 0, ms) is a fixed wait of N ms in both cases, 3000 = as before; the surveys started
	 * after the root (redwood_input_init) keep their 3 s.
	 */
	(void)PE_parse_boot_argn("iceufs_startwait", &startwait, sizeof(startwait));
	(void)PE_parse_boot_argn("iceufs_late", &ufs_late, sizeof(ufs_late));
	poll = by_root && startwait == 0;
	run_us = 2000000;
	if (!poll) {
		delay_for_interval(startwait != 0 ? startwait : 3000, NSEC_PER_MSEC);
	}
	if (PE_parse_boot_argn("iceufs_hc", &hc_pa, sizeof(hc_pa)) && (hc_pa == 0 || (hc_pa & 0xfff) != 0)) {
		say("iceufs_hc %#llx is not a page address: not used\n", hc_pa);
		return;
	}
	if (hc_pa != UFSHC_PHYS) {
		say("the controller at %#llx (iceufs_hc), not the Pad's %#lx\n", hc_pa, UFSHC_PHYS);
	}
	hc = ml_io_map(hc_pa, UFSHC_SIZE);
	if (hc == 0) {
		return;
	}
	if (poll) {
		uint32_t waited = 0;
		bool ready;

		/*
		 * What run() demands of every command: controller enabled, list running (U-Boot leaves both set long before),
		 * the list READY (HCS) and no doorbell bit set. Not ready in 3 s ends as it did before.
		 */
		for (;;) {
			ready = (rd(hc + REG_HCE) & 1) && (rd(hc + REG_UTRLRSR) & 1) && (rd(hc + REG_HCS) & HCS_UTRLRDY) &&
			    rd(hc + REG_UTRLDBR) == 0;
			if (ready || waited >= 3000) {
				break;
			}
			delay_for_interval(20, NSEC_PER_MSEC);
			waited += 20;
		}
		/* the unit has the patience it had in the old 3 s as well: TEST UNIT READY 150 times, 20 ms apart (probe) */
		tur_tries = 150;
		say("start: the controller is %s after %u ms (iceufs_startwait=0: looked at every 20 ms, 3 s at most)\n",
		    ready ? "ready" : "NOT ready", waited);
		if (ufs_late & 1) {
			/* D1: until the unit has answered (probe sets it back), and READ CAPACITY(16) gets the 150 tries */
			run_us = 5000000;
			say("start: iceufs_late=%u: a command may take 5 s until TEST UNIT READY is answered, READ CAPACITY(16) "
			    "%u tries\n", ufs_late, tur_tries);
		}
	}
	cfg = rd(hc + REG_VER) >= 0x400 ? rd(hc + REG_MEM_CFG) : 0;     /* (MCQ is UFSHCI 4.0's) */
	say("stage %u: CAP %#x, VER %#x, HCS %#x, HCE %#x, IS %#x, IE %#x, UTRLBA %#x:%#x, DBR %#x, RSR %#x, MEM_CFG %#x\n",
	    stage, rd(hc + REG_CAP), rd(hc + REG_VER), rd(hc + REG_HCS), rd(hc + REG_HCE), rd(hc + REG_IS), rd(hc + REG_IE),
	    rd(hc + REG_UTRLBAU), rd(hc + REG_UTRLBA), rd(hc + REG_UTRLDBR), rd(hc + REG_UTRLRSR), cfg);
	if (!(rd(hc + REG_HCE) & 1) || !(rd(hc + REG_UTRLRSR) & 1) || (cfg & 1)) {
		say("the controller is not enabled / the list not running / MCQ mode: not used\n");
		return;
	}
	utrd_pa = (uint64_t)rd(hc + REG_UTRLBAU) << 32 | (rd(hc + REG_UTRLBA) & ~0x3ffu);
	if (PE_parse_boot_argn("iceufs_ownlist", &ownlist, sizeof(ownlist)) && ownlist != 0) {
		/* (U-Boot's list is not read: its memory may be the kernel's now) */
		say("U-Boot's list at %#llx (%s the kernel's memory): iceufs_ownlist=1, the list moves into a page of the "
		    "kernel's\n", utrd_pa, outside_window(utrd_pa, 4096) ? "outside" : "INSIDE");
		if (stage < 2 || !own_list()) {
			return;
		}
	} else {
		if (!outside_window(utrd_pa, 4096)) {
			say("U-Boot's list at %#llx is inside the kernel's memory (or the window is unknown): not used "
			    "(iceufs_ownlist=1 would move the list)\n", utrd_pa);
			return;
		}
		utrd = ml_io_map(utrd_pa & ~0xfffull, 0x2000) + (utrd_pa & 0xfff);
		ucd_pa = (uint64_t)rd(utrd + 20) << 32 | (rd(utrd + 16) & ~0x7fu);
		say("U-Boot's slot 0 at %#llx: %08x %08x %08x %08x, command descriptor %#llx, response at +%u dw (%u dw), PRDT "
		    "at +%u dw, %u entries\n", utrd_pa, rd(utrd), rd(utrd + 4), rd(utrd + 8), rd(utrd + 12), ucd_pa,
		    rd(utrd + 24) >> 16, rd(utrd + 24) & 0xffff, rd(utrd + 28) >> 16, rd(utrd + 28) & 0xffff);
		if (ucd_pa == 0 || !outside_window(ucd_pa, UCD_SIZE) || (rd(utrd + 24) >> 16) * 4 != UCD_RESP ||
		    (rd(utrd + 28) >> 16) * 4 != UCD_PRDT) {
			say("the command descriptor is not U-Boot's layout (512 / 1024): not used\n");
			return;
		}
		ucd = ml_io_map(ucd_pa & ~0xfffull, 0x2000) + (ucd_pa & 0xfff);
	}
	if (stage < 2) {
		return;
	}
	if (kmem_alloc(kernel_map, &buffer, BUF_SIZE, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) !=
	    KERN_SUCCESS) {
		return;
	}
	dma_census();
	lck_mtx_lock(&iceufs_mtx);
	device = probe(stage, mb);
	if (lun_blocks != 0 && !dead) {
		dev_state();            /* kit2 g-hw (D4): the state line; native-ufs-wb=1 */
	}
	lck_mtx_unlock(&iceufs_mtx);
	if (lun_blocks != 0 && icevar_mode == 0) {
		/*
		 * LUN 0 for the kernel's UFS root (hakios_iceland_ufs_root_read): READ CAPACITY(16) gave 4096-byte blocks and no
		 * fence is set. (`device` is the iceufs=3/4 surveys' answer: it is false below stage 3 by design.)
		 * S8-5 first: the windows checked (armed with iceufs_write=1), the write self-test, the log.
		 */
		win_start();
		nat_start(own_moved);   /* iceufs_native=1 only (its self-test first); without it this returns at once */
		__asm__ volatile ("dmb sy" ::: "memory");
		root_state = 1;
		say("LUN 0 open to the kernel's root reader: %llu blocks of %u bytes, read only\n", lun_blocks, BLOCK);
		sha_ranges();
		coh_probe();            /* INST18W3 K12: iceufs_coh=1 only (read only) */
	}
	if (icevar_mode != 0) {
		if (stage == 2 && lun_blocks != 0) {
			icevar_run(icevar_mode);
		} else {
			say("icevar: needs iceufs=2 and the unit's capacity: not done\n");
		}
		return;
	}
	if (stage < 4 || !device) {
		if (stage >= 4) {
			say("SELF-TEST FAIL: the unit is not offered as a device\n");
		}
		return;
	}
	if (!gpt_read(false) || !devices_up()) {
		say("SELF-TEST FAIL: no device\n");
		return;
	}
	/*
	 * The self-test opens /dev/riceufs0sN by path: it needs the root and /dev. Started early by the UFS root's wait,
	 * this thread waits here for redwood_input_init (after devfs is mounted); with no root it never comes.
	 */
	if (!devfs_up) {
		say("the self-test waits for the root and /dev\n");
		while (!devfs_up && !closing) {
			delay_for_interval(200, NSEC_PER_MSEC);
		}
		if (closing) {
			return;
		}
	}
	self_test();
}

/*
 * LUN 0 for the kernel's UFS root (S8-1). Wait up to `ms` for the unit: 0 and its blocks (4096 bytes each) once it is up,
 * ENODEV when it never will be in this boot (no iceufs, the controller not as U-Boot leaves it, the probe failed, an
 * icevar fence), ETIMEDOUT while the probe has not finished.
 */
static void iceufs_start(bool by_root);

int
hakios_iceland_ufs_root_wait(uint32_t ms, uint64_t *blocks)
{
	iceufs_start(true);         /* (before the root: redwood_input_init comes only after it) */
	for (uint32_t waited = 0; root_state == 0 && waited < ms; waited += 20) {
		delay_for_interval(20, NSEC_PER_MSEC);
	}
	__asm__ volatile ("dmb sy" ::: "memory");
	if (root_state != 1) {
		return root_state == 0 ? ETIMEDOUT : ENODEV;
	}
	*blocks = lun_blocks;
	return 0;
}

/* LUN 0 blocks [lba, lba + blocks) into dst (kernel memory): READ(16) through the slot, 512 KB per command; 0 or errno */
int
hakios_iceland_ufs_root_read(uint64_t lba, uint32_t blocks, void *dst)
{
	uint8_t *out = dst;

	if (root_state != 1 || dst == NULL || blocks == 0 || lba >= lun_blocks || blocks > lun_blocks - lba) {
		return EINVAL;
	}
	if (nat_on) {
		/* iceufs_native=1: READ(16) of 1 MB per queued tag, up to 8 at a time */
		n_root_reads++;
		return nat_rw(lba, blocks, out, false, NAT_QD_MOST);
	}
	while (blocks > 0) {
		uint32_t n = LESSER_U32(blocks, BUF_BLOCKS);
		const char *problem;

		lck_mtx_lock(&iceufs_mtx);
		problem = read_blocks(lba, n);
		if (problem == NULL) {
			memcpy(out, (const void *)buffer, (size_t)n * BLOCK);     /* our own buffer: normal memory */
			n_root_reads++;
		}
		lck_mtx_unlock(&iceufs_mtx);
		if (problem != NULL) {
			if (said_fail++ < 8) {
				say("root read of LUN 0 blocks %llu+%u: %s\n", lba, n, problem);
			}
			return EIO;
		}
		out += (size_t)n * BLOCK;
		lba += n;
		blocks -= n;
	}
	return 0;
}

/*
 * The thread starts once: from redwood_input_init (bsd_init, after the root is mounted: the iceufs=N surveys), or
 * earlier from the root's wait (hakios_iceland_ufs_root_wait: the UFS root needs LUN 0 before there is a root).
 */
static volatile uint32_t started;

static void
iceufs_start(bool by_root)
{
	uint32_t stage = 0, expected = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("iceufs", &stage, sizeof(stage)) || stage == 0) {
		root_state = -1;
		return;
	}
	if (!__atomic_compare_exchange_n(&started, &expected, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
		return;
	}
	if (stage > 4) {
		stage = 4;
	}
	if (PE_parse_boot_argn("icevar", &icevar_mode, sizeof(icevar_mode)) && icevar_mode > 2) {
		icevar_mode = 0;        /* (only 1 and 2 exist) */
	}
	if (kernel_thread_start(iceufs_thread, (void *)(uintptr_t)(stage | (by_root ? ICEUFS_BY_ROOT : 0)), &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	} else {
		root_state = -1;
	}
	uint32_t rtest = 0;
	if (PE_parse_boot_argn("iceufs_rtest", &rtest, sizeof(rtest)) && rtest == 2 &&
	    kernel_thread_start(rst_selftest_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);      /* iceufs_rtest=2: the self-triggered reset */
	}
}

void
hakios_iceland_ufs_init(void)
{
	devfs_up = true;        /* (called from redwood_input_init, after devfs is mounted on the root) */
	__asm__ volatile ("dmb sy" ::: "memory");
	iceufs_start(false);
}

extern void loader_log_putc(char c);            /* osfmk/arm64/loader_return.c: the return log */
extern boolean_t ml_get_interrupts_enabled(void);

/*
 * A closing line. loader_return() also runs in the boot processor's cross-call, interrupts off (reset-after's way out:
 * reenter_uboot.c reenter_uboot_from_thread), and console output there is a panic outside the debugger ("Console I/O
 * from interrupt-disabled context", serial_console.c console_io_allowed; tablet run w2-vsync-1, where the thread of
 * the command in the slot was the one the cross-call interrupted). The line then goes to the return log alone, as
 * iceusb's quiesce lines do (hakios_iceland_usbcon.c note()).
 */
static void
close_say(const char *line)
{
	if (ml_get_interrupts_enabled()) {
		printf("%s", line);
		return;
	}
	for (const char *c = line; *c != 0; c++) {
		loader_log_putc(*c);
	}
}

/*
 * The run is ending (loader_return, before the other processors are stopped): no command is started from here on,
 * and one in the slot is waited for (3 s at most) so that U-Boot's descriptors are back when U-Boot gets control.
 * No lock is taken (this may be a panic).
 */
static void
close_now(bool locked)
{
	uint64_t deadline;

	if (nat_on) {
		nat->irq_use = false;   /* iceufs_native=1: polled from here on (this may be a panic, interrupts off) */
	}
	/* S8-5: the log's last round, only when nothing waits for it (see "the log window"); the lock is then kept */
	if (lg.open && (locked || (!ml_at_interrupt_context() && !in_run && lck_mtx_try_lock(&iceufs_mtx)))) {
		if (nat_on && !locked) {
			/* P123-109-fix: as hakios_iceland_ufs_close_panic: no host reset (its mutex), 1 s a command */
			nat->rst_on = 0;
			nat->tmo_wr = 1000000;
		}
		if ((rd(hc + REG_HCE) & 1) && (rd(hc + REG_HCS) & HCS_UTRLRDY) && !(rd(hc + REG_UTRLDBR) & 1) &&
		    (rd(hc + REG_UTRLRSR) & 1)) {
			(void)lg_round(true);
		}
		lg.open = false;
	}
	if (locked && nat_q31() && win_armed && !dead && nat->wsince != 0) {
		nat_close_flush();      /* GAIN8 item 8, iceufs_q31: the queue's writes flushed before closing is set */
	}
	if (nat_on && locked && nat->ah8_on) {
		nat_ah8_off();          /* (the lock is held: a read, U-Boot's AHIT back, TEST UNIT READY) */
	}
	closing = true;
	__asm__ volatile ("dmb sy" ::: "memory");
	clock_interval_to_deadline(3, NSEC_PER_SEC, &deadline);
	while ((in_run || (nat != NULL && nat->in_flight != 0)) && mach_absolute_time() < deadline) {
		__builtin_arm_yield();
	}
	if (in_run) {
		close_say("iceufs: closing: a command is still in U-Boot's slot\n");
	} else if (own_moved && !(rd(hc + REG_UTRLDBR) & 1)) {
		/* iceufs_ownlist: U-Boot's list base back, with the list stopped while it changes */
		wr(hc + REG_UTRLRSR, 0);
		__asm__ volatile ("dsb sy" ::: "memory");
		wr(hc + REG_UTRLBA, uboot_utrlba);
		wr(hc + REG_UTRLBAU, uboot_utrlbau);
		__asm__ volatile ("dsb sy" ::: "memory");
		wr(hc + REG_UTRLRSR, 1);
		__asm__ volatile ("dsb sy" ::: "memory");
		own_moved = false;
		char line[80];

		snprintf(line, sizeof(line), "iceufs: closing: U-Boot's list base %#x:%#x is back\n", uboot_utrlbau, uboot_utrlba);
		close_say(line);
	}
	if (nat_on) {
		nat_close();            /* iceufs_native=1: U-Boot's list base back, even with a command stuck in ours */
	}
}

void
hakios_iceland_ufs_close(void)
{
	if (hc != 0) {
		close_now(false);
	}
}

/*
 * P123-109 (and -fix): a panic that waits for its reset (osfmk/arm64/psci_halt.c psci_panic_reset_wait, before the wait).
 * ONLY the log's last round, no close_now(): the panic's first line goes after the message buffer's bytes, the commands are
 * polled, with no host reset (its recovery takes a mutex, which with preemption off is a second panic and an immediate
 * reset) and 1 s a command instead of iceufs_tmo's 30 s: a dead unit costs about 1.1 s (the first failing command ends
 * the round), a slow unit that still answers the sum of its commands, never the 30 s a command had. The queue,
 * the list base and the wait stay as they are (loader_return's close does them later; other processors' writes keep
 * their time). The storage lock is only tried (and kept when the round ran): when something holds it, or a command is in
 * the slot, nothing is written. Every write is the log window's own through the same guards; no guard is changed.
 * Returns NULL when the round is on the medium, else the reason (psci_panic_reset_wait prints it).
 * Not saved: a crash while another processor holds the storage lock (a flush, a log round, the clean-up at start), or the
 * storage driver's own panic with its lock held. psci-panic-flush=0 on the line leaves this uncalled.
 */
const char *
hakios_iceland_ufs_close_panic(const char *text)
{
	const char *why = "the storage lock is held or a command is in the slot";

	if (hc == 0 || !lg.open) {
		return "no storage log is open";
	}
	if (text != NULL) {
		uint32_t n = 0;

		while (text[n] != '\0' && n < sizeof(lg.pan) - 2) {
			lg.pan[n] = text[n];
			n++;
		}
		lg.pan[n++] = '\n';
		lg.pan_x = 0;
		__asm__ volatile ("dmb sy" ::: "memory");
		lg.pan_n = n;
	}
	if (nat_on) {
		nat->irq_use = false;           /* polled */
		nat->rst_on = 0;                /* a dying kernel: no host reset, no queue lock */
		nat->tmo_wr = 1000000;          /* 1 s a command; the first that fails ends the round */
	}
	if (!in_run && lck_mtx_try_lock(&iceufs_mtx)) {
		if ((rd(hc + REG_HCE) & 1) && (rd(hc + REG_HCS) & HCS_UTRLRDY) && !(rd(hc + REG_UTRLDBR) & 1) &&
		    (rd(hc + REG_UTRLRSR) & 1)) {
			why = lg_round(true);   /* NULL: the round is on the medium */
		} else {
			why = "the controller is not ready";
		}
		lg.open = false;
	}
	return why;
}

/*
 * reset-after's thread, before it hands loader_return() to the boot processor by a cross-call (reenter_uboot.c
 * reenter_uboot_from_thread). The cross-call may interrupt the very thread that has a command in the slot: in_run then
 * stays set for all of the close's wait, and U-Boot gets control with our command in its descriptors (tablet run
 * w2-vsync-1). So the close is made here, on a thread, first: the lock every run() is made under is taken (3 s at
 * most) and kept, which waits for the command in the slot and lets no other start; then the log's last round, no
 * more commands, U-Boot's list base back (the descriptors are put back by each run()). Storage requests from here on
 * are refused or wait: the run is over. The close in loader_return() then finds nothing left to do.
 */
void
hakios_iceland_ufs_close_before_jump(void)
{
	uint64_t deadline;

	if (hc == 0) {
		return;
	}
	clock_interval_to_deadline(3, NSEC_PER_SEC, &deadline);
	while (!lck_mtx_try_lock(&iceufs_mtx)) {
		if (mach_absolute_time() >= deadline) {
			printf("iceufs: not closed before the jump: its lock stayed held for 3 s\n");
			return;
		}
		delay_for_interval(1, NSEC_PER_MSEC);
	}
	close_now(true);
	printf("iceufs: closed before the jump (no command in the slot: %s)\n", in_run ? "NO" : "yes");
}
