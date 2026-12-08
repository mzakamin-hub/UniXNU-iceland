// SPDX-License-Identifier: BSD-2-Clause-Patent
// The macOS root on iceland's UFS (plan S8-1, MACOS-REPLACES-BLISSROM.md section 3): the transport of the root windows
// (RootWindows.cpp) on LUN 0 of the Pad's UFS, sheng's way (ShengUfs 57f031c: the storage driver on the platform root
// finds userdata on the unit and publishes the verified windows of the images in it), over the kernel's read-only UFS
// path: xnu bsd/dev/hakios_iceland_ufs.c, which borrows the transfer slot U-Boot leaves running (iceufs=2 or more).
//
// native-ufs-root=1 starts it (SourceStorage.cpp). It waits for that path to report the unit up
// (native-ufs-wait=<ms>, default 30000), reads LUN 0's GPT (header and entry CRCs, 4096-byte blocks), takes the one
// entry named "userdata", and hands the windows a reader of that partition. The root windows never write: READ(16) is
// the only data command they send.
//
// S8-5: the Data store on the data window (below, "the Data store"): RamBlock's persistent-store hooks over the kernel's
// data window, which only the UFS path's own range check lets a write into (iceufs_write=1, hakios_iceland_ufs.c "the
// data and log windows"). The log window is the UFS path's own (its SHLOG001 writer).
//
// What it does not do (yet): ShengUfs's own host bring-up and queueing (the slot U-Boot left is enough), and the table
// page cache of 57f031c (the windows wire their whole tables, as on VirtIO).
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include "RootWindows.h"

extern "C" {
// xnu bsd/dev/hakios_iceland_ufs.c: LUN 0 in 4096-byte blocks through U-Boot's slot; S8-5's data window.
int hakios_iceland_ufs_root_wait(uint32_t ms, uint64_t *blocks);
int hakios_iceland_ufs_root_read(uint64_t lba, uint32_t blocks, void *dst);
int hakios_iceland_ufs_win_data(uint64_t *first, uint64_t *blocks);
int hakios_iceland_ufs_win_write(uint64_t lba, uint32_t blocks, const void *src);
int hakios_iceland_ufs_win_sync(void);
unsigned hakios_iceland_ufs_gpt_check(void);
// NativeRamBlock.cpp's report of its overlay (the same archive)
extern volatile uint32_t native_data_persist_state, native_data_persist_header;
extern volatile uint64_t native_data_persist_pages, native_data_persist_loaded, native_data_persist_writes,
                         native_data_persist_errors, native_data_persist_present;
volatile uint32_t native_iceland_ufs_ready = 0;
volatile uint64_t native_iceland_ufs_lun_blocks = 0;
volatile uint64_t native_iceland_ufs_userdata_first = 0;
volatile uint64_t native_iceland_ufs_userdata_blocks = 0;
volatile uint64_t native_iceland_ufs_read_bytes = 0;
volatile uint32_t native_iceland_ufs_read_failures = 0;
}

namespace {
constexpr uint64_t kBlock = 4096;
uint32_t crc32Le(const uint8_t *p, size_t n)
{
  uint32_t c = 0xffffffffU;
  while (n--) {
    c ^= *p++;
    for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xedb88320U & (0U - (c & 1)));
  }
  return ~c;
}
uint32_t le32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24; }
uint64_t le64(const uint8_t *p) { return le32(p) | static_cast<uint64_t>(le32(p + 4)) << 32; }
bool nameIs(const uint8_t *utf16, const char *ascii)
{
  for (unsigned i = 0; i < 36; ++i) {
    uint16_t c = static_cast<uint16_t>(utf16[2 * i] | utf16[2 * i + 1] << 8);
    if (c != static_cast<uint8_t>(ascii[i])) return false;
    if (!c) return true;
  }
  return false;
}
}

class NativeIcelandUfs : public IOService {
  OSDeclareDefaultStructors(NativeIcelandUfs)
  uint64_t lunBlocks = 0;
  uint64_t first = 0;
  uint64_t blocks = 0;
  bool online = false;
  const char *findUserdata();
  static IOReturn rootRead(void *context, uint64_t offset, uint64_t bytes, void *destination);
  static bool rootOnline(void *context);
public:
  bool start(IOService *provider) override;
};
OSDefineMetaClassAndStructors(NativeIcelandUfs, IOService)

// LUN 0's GPT: the one partition named userdata. 0, or why not.
const char *NativeIcelandUfs::findUserdata()
{
  auto *header = static_cast<uint8_t *>(IOMallocZero(kBlock));
  auto *entries = static_cast<uint8_t *>(IOMallocZero(4 * kBlock));
  const char *why = nullptr;
  unsigned found = 0;
  do {
    if (!header || !entries) { why = "no memory"; break; }
    if (hakios_iceland_ufs_root_read(1, 1, header)) { why = "LUN 0 block 1 unreadable"; break; }
    if (memcmp(header, "EFI PART", 8) || le32(header + 12) != 92) { why = "no GPT header in LUN 0 block 1"; break; }
    uint8_t copy[92];
    memcpy(copy, header, sizeof(copy));
    bzero(copy + 16, 4);
    const uint64_t entriesLba = le64(header + 72);
    const uint32_t count = le32(header + 80), size = le32(header + 84);
    if (crc32Le(copy, sizeof(copy)) != le32(header + 16) || le64(header + 24) != 1 || size != 128 || !count ||
        count > 128 || entriesLba < 2 || entriesLba + 4 > lunBlocks) { why = "LUN 0's GPT header refused"; break; }
    const uint32_t entryBlocks = static_cast<uint32_t>((count * 128 + kBlock - 1) / kBlock);
    if (hakios_iceland_ufs_root_read(entriesLba, entryBlocks, entries) || crc32Le(entries, count * 128) != le32(header + 88)) {
      why = "LUN 0's GPT entries refused";
      break;
    }
    for (uint32_t i = 0; i < count; ++i) {
      const uint8_t *e = entries + 128 * i;
      if (!nameIs(e + 56, "userdata")) continue;
      ++found;
      first = le64(e + 32);
      const uint64_t last = le64(e + 40);
      blocks = last >= first && last < lunBlocks ? last - first + 1 : 0;
    }
    if (found != 1 || !blocks) why = found ? (found > 1 ? "more than one userdata" : "userdata outside the unit") : "no userdata";
  } while (false);
  if (header) IOFree(header, kBlock);
  if (entries) IOFree(entries, 4 * kBlock);
  return why;
}

// [offset, offset + bytes) of userdata: whole blocks only (the windows ask for nothing else).
IOReturn NativeIcelandUfs::rootRead(void *context, uint64_t offset, uint64_t bytes, void *destination)
{
  auto *self = static_cast<NativeIcelandUfs *>(context);
  auto *out = static_cast<uint8_t *>(destination);
  if (!self || !out || ((offset | bytes) & (kBlock - 1)) || offset / kBlock > self->blocks ||
      bytes / kBlock > self->blocks - offset / kBlock) return kIOReturnBadArgument;
  uint64_t lba = self->first + offset / kBlock, left = bytes / kBlock;
  while (left) {
    const uint32_t n = left > 16384 ? 16384 : static_cast<uint32_t>(left);
    if (hakios_iceland_ufs_root_read(lba, n, out)) {
      __atomic_fetch_add(&native_iceland_ufs_read_failures, 1, __ATOMIC_RELAXED);
      return kIOReturnIOError;
    }
    __atomic_fetch_add(&native_iceland_ufs_read_bytes, static_cast<uint64_t>(n) * kBlock, __ATOMIC_RELAXED);
    lba += n;
    left -= n;
    out += static_cast<size_t>(n) * kBlock;
  }
  return kIOReturnSuccess;
}

bool NativeIcelandUfs::rootOnline(void *context)
{
  return context && static_cast<NativeIcelandUfs *>(context)->online;
}

bool NativeIcelandUfs::start(IOService *provider)
{
  if (!IOService::start(provider)) return false;
  uint32_t wait = 30000;
  PE_parse_boot_argn("native-ufs-wait", &wait, sizeof(wait));
  int error = hakios_iceland_ufs_root_wait(wait, &lunBlocks);
  if (error || lunBlocks < 16) {
    IOLog("NativeIcelandUfs: the UFS path offers no LUN 0 (%s after %u ms): iceufs=2 or more, and the controller as "
          "U-Boot leaves it\n", error == ETIMEDOUT ? "not up" : "not available", wait);
    return false;
  }
  native_iceland_ufs_lun_blocks = lunBlocks;
  if (const char *why = findUserdata()) {
    IOLog("NativeIcelandUfs: LUN 0, %llu blocks of 4096 bytes: %s\n", (unsigned long long)lunBlocks, why);
    return false;
  }
  native_iceland_ufs_userdata_first = first;
  native_iceland_ufs_userdata_blocks = blocks;
  online = true;
  IOLog("NativeIcelandUfs: LUN 0, %llu blocks of 4096 bytes; userdata blocks %llu..%llu (%llu blocks)\n",
        (unsigned long long)lunBlocks, (unsigned long long)first, (unsigned long long)(first + blocks - 1),
        (unsigned long long)blocks);
  NativeRootSource source = {this, this, rootRead, rootOnline, blocks * kBlock, "UFS"};
  const unsigned windows = native_root_windows_start(&source);
  if (!windows) {
    online = false;
    return false;
  }
  native_iceland_ufs_ready = 1;
  registerService();
  return true;
}

// ---- S8-5: the Data store ------------------------------------------------------------------------------------------
// RamBlock's persistent-store hooks (UniXNU RamBlock 4be2d7e NativeRamBlock.cpp:33-40; 737f6da adds a seventh,
// native_ufs_store_write_cached, NativeRamBlock.cpp:45-46 there, served below since k1) the way
// sheng's NativeUfs serves them (ShengUfs 99d8bcd NativeUfs.cpp:1229-1339), bound by LBA as piano's data-store-lba: the
// store's window is the kernel's data window (hakios_iceland_ufs_win_data: LUN 0 block 45587712, where W1 wrote the
// SHNGDATA version 1 header and the empty presence bitmap), never a place computed here. The format and its crash rules
// are RamBlock's PersistOverlay.h (the same at 60a54ce and 737f6da): block 0 the header, blocks 1..B the presence bitmap,
// page i at block 1 + B + i, valid only when its bit is set. Write through (data-fua=1, or before k1): a run of pages goes to
// the medium (WRITE(10) FUA), then the bitmap blocks that gained a bit (FUA), both before the system's write completes. Write
// back (k1, RamBlock 737f6da's default: this store offers native_ufs_store_write_cached, below): the bitmap blocks wait for
// the next synchronize or 5 s idle, after a sync. Either way a bit on the medium never names a page that is not.
//   data-persist=2  read-write (RamBlock's direct mode: changed pages live in the window only), when the kernel's windows
//                   are armed (iceufs_write=1, its checks and self-test passed); otherwise as 1
//   data-persist=1  read only: this seed's overlay applied (its pages read into RAM), nothing written
//   absent, 0       off: the Data volume runs from the seed in RAM, as before S8-5
// A window that holds no overlay of this seed is kept as it is, unless data-reset=1 (RamBlock 737f6da's Install and boot;
// before 8c83f51 sheng-data-reset=1, which our ice2 copy still reads when data-reset= is absent) asks for it to be made anew. Reports: "NativeIcelandUfs: Data ..." after the open (from the GPT check
// RamBlock makes right after it) and every 30 s while the counters change.
namespace {
uint64_t storeFirst = 0, storeBlocks = 0;
unsigned storeOpened = 0, storeChecks = 0;

unsigned storeMode()
{
  uint32_t want = 0;
  uint64_t first = 0, room = 0;
  if (!native_iceland_ufs_ready || !PE_parse_boot_argn("data-persist", &want, sizeof(want)) || want > 2) return 0;
  const unsigned can = static_cast<unsigned>(hakios_iceland_ufs_win_data(&first, &room));
  return want < can ? want : can;
}

void storeReport()
{
  IOLog("NativeIcelandUfs: Data %s at %llu: state %u hdr %u, %llu/%llu present, %llu w, %llu r, %llu err\n",
        storeOpened == 2 ? "rw" : "ro", (unsigned long long)storeFirst, native_data_persist_state,
        native_data_persist_header, (unsigned long long)native_data_persist_present,
        (unsigned long long)native_data_persist_pages, (unsigned long long)native_data_persist_writes,
        (unsigned long long)native_data_persist_loaded, (unsigned long long)native_data_persist_errors);
}

void storeReporter(void *, wait_result_t)
{
  uint64_t last = 0;
  for (;;) {
    IOSleep(30000);
    const uint64_t now = native_data_persist_writes + native_data_persist_loaded + native_data_persist_errors;
    if (now != last) {
      last = now;
      storeReport();
    }
  }
}
}

extern "C" unsigned native_ufs_store_mode(void)
{
  return storeMode();
}

extern "C" int native_ufs_store_open(uint64_t blocks, uint64_t *firstLba, const char **why)
{
  uint64_t first = 0, room = 0;
  const unsigned mode = storeMode();
  const char *reason = !mode ? "off" : storeOpened ? "twice" :
                       hakios_iceland_ufs_win_data(&first, &room) < 1 || !blocks || blocks > room ? "window" : nullptr;
  if (why) *why = reason ? reason : "";
  if (reason) return 0;
  storeFirst = first;
  storeBlocks = blocks;
  storeOpened = mode;
  if (firstLba) *firstLba = first;
  thread_t thread;
  if (kernel_thread_start(storeReporter, nullptr, &thread) == KERN_SUCCESS) thread_deallocate(thread);
  return 1;
}

extern "C" int native_ufs_store_read(uint64_t rel, uint32_t blocks, void *dst)
{
  return storeOpened && dst && blocks && rel < storeBlocks && blocks <= storeBlocks - rel &&
         !hakios_iceland_ufs_root_read(storeFirst + rel, blocks, dst);
}

extern "C" int native_ufs_store_write(uint64_t rel, uint32_t blocks, const void *src)
{
  return storeOpened == 2 && src && blocks && rel < storeBlocks && blocks <= storeBlocks - rel &&
         !hakios_iceland_ufs_win_write(storeFirst + rel, blocks, src);
}

// k1 (25 Nov 2026), sheng's write back (RamBlock aad2a16/525abe5, at 737f6da in this archive; ShengUfs 16b
// NativeUfs.cpp:1616-1627): a store that offers native_ufs_store_write_cached runs RamBlock's direct mode write back
// (data-fua=1 on the line turns it off): the bitmap bits of new pages stay in memory until a synchronize, or the 5 s idle
// timer, which syncs, writes the changed bitmap blocks and syncs again, so a bit on the medium never names a page that is not.
// Sheng's cached write is WRITE(10) without FUA. Ours goes through hakios_iceland_ufs_win_write_cached: the weak default
// below is the kernel's FUA window write (pages durable at once, only the bitmap deferred); a kernel that defines the
// symbol strongly (a WRITE(10) without FUA in bsd/dev/hakios_iceland_ufs.c, the same window whitelist) takes its place at link.
extern "C" __attribute__((weak)) int hakios_iceland_ufs_win_write_cached(uint64_t lba, uint32_t blocks, const void *src)
{
  return hakios_iceland_ufs_win_write(lba, blocks, src);
}

extern "C" int native_ufs_store_write_cached(uint64_t rel, uint32_t blocks, const void *src)
{
  return storeOpened == 2 && src && blocks && rel < storeBlocks && blocks <= storeBlocks - rel &&
         !hakios_iceland_ufs_win_write_cached(storeFirst + rel, blocks, src);
}

extern "C" int native_ufs_store_sync(void)
{
  return storeOpened == 2 && !hakios_iceland_ufs_win_sync();
}

// STOR (6 Dec 2026), icestor_lim: the bytes one request may carry, which RootWindows.cpp and RamBlock ice3 publish as
// IOMaximumByteCountRead/Write. The kernel's hakios_iceland_ufs_xfer_most (xnu stor-1) answers with our UFS host's 1 MiB a
// command, or LUN 0's MAXIMUM TRANSFER LENGTH (VPD B0h) when that is less; the weak default (a kernel without it) is 1 MiB.
extern "C" __attribute__((weak)) uint32_t hakios_iceland_ufs_xfer_most(void)
{
  return 1024 * 1024;
}

extern "C" uint32_t native_ufs_xfer_most(void)
{
  return hakios_iceland_ufs_xfer_most();
}

// STOR (6 Dec 2026): UNMAP of the store's freed pages. STORAGE WRITE: IT DISCARDS BLOCKS; nothing of it acts without
// iceufs_trim=1 on the line (the kernel reads the word; not built in). RamBlock ice3's hooks (NativeRamBlock.cpp doUnmap,
// DirectUnmap.h) the way yzddmr6/onepluspad-2pro-macos c7c8bc3 "storage: unmap the Data store's freed pages on UFS"
// (yzddmr6, BSD-2-Clause-Patent; drivers/soc/ufs/NativeUfs.cpp native_ufs_store_unmap_open / _unmap, RootUnmap.h
// ufsUnmapWindowRun) serves them, over the kernel's hakios_iceland_ufs_win_unmap_open / _unmap (xnu
// bsd/dev/hakios_iceland_ufs.c "UNMAP of the Data store's freed pages": the probe, the command, and the whitelist that
// holds every UNMAP to the page area inside the data window). The weak defaults below answer for a kernel without them.
//   native_ufs_store_unmap_open(floor, &max, &why)  `floor` is the window block of the store's page 0
//       (persist::pageBlock(pages, 0) = 1 + the bitmap blocks). Once, and only read-write. The kernel is handed the page
//       area as LUN 0 blocks [storeFirst + floor, storeFirst + storeBlocks): never the header, never the bitmap.
//   native_ufs_store_unmap(rel, blocks)  the window's blocks [rel, rel + blocks), only inside [floor, storeBlocks).
extern "C" __attribute__((weak)) int hakios_iceland_ufs_win_unmap_open(uint64_t, uint64_t, uint32_t *most)
{
  *most = 0;
  return ENOTSUP;
}

extern "C" __attribute__((weak)) int hakios_iceland_ufs_win_unmap(uint64_t, uint64_t)
{
  return ENOTSUP;
}

namespace {
uint64_t storeUnmapFloor = 0;
}

extern "C" int native_ufs_store_unmap_open(uint64_t floor, uint32_t *maxBlocks, const char **why)
{
  const char *reason = nullptr;
  uint32_t most = 0;
  *maxBlocks = 0;
  if (storeOpened != 2) reason = "the store is not read-write";
  else if (storeUnmapFloor) reason = "already open";
  else if (floor < 2 || floor >= storeBlocks) reason = "no page area in the window";
  else {
    const int error = hakios_iceland_ufs_win_unmap_open(storeFirst + floor, storeBlocks - floor, &most);
    if (error == ENOTSUP) reason = "no iceufs_trim=1 on the line";
    else if (error || !most) reason = "the UFS path refused (its \"iceufs: trim:\" line says why)";
  }
  if (!reason) {
    storeUnmapFloor = floor;
    *maxBlocks = most;
  }
  if (why) *why = reason ? reason : "";
  return !reason;
}

extern "C" int native_ufs_store_unmap(uint64_t rel, uint64_t blocks)
{
  return storeOpened == 2 && storeUnmapFloor && blocks && rel >= storeUnmapFloor && rel < storeBlocks &&
         blocks <= storeBlocks - rel && !hakios_iceland_ufs_win_unmap(storeFirst + rel, blocks);
}

// RamBlock asks before and right after it opens the overlay; after the open, its result is reported once.
extern "C" unsigned native_ufs_store_gpt_check(void)
{
  const unsigned changed = hakios_iceland_ufs_gpt_check();
  if (storeOpened && ++storeChecks == 1) storeReport();
  return changed;
}
