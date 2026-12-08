// SPDX-License-Identifier: BSD-2-Clause-Patent
// iceland's root windows (plan S8-1, MACOS-REPLACES-BLISSROM.md section 3, D-S8a). The transport hands over a disk
// that holds the macOS image of userdata (base/tools/iceland/mk-userdata.py) and reads it raw; this file finds the
// windows in it, matches each to its owner policy, and publishes each as a read-only block device that checks every
// 4 KiB block against that policy before it hands it up.
//
// Finding the windows: the inner GPT (block 1 of the image, 4096-byte blocks, 128 entries at block 2; header and entry
// CRCs) names os-a, systemos-a and vroot-a; block 0 of vroot-a holds a SHNGROOT version 2 manifest, sheng's root
// manifest (UniXNU scripts/unixnu/userdata.py: "SHNGROOT", u32 version, u32 count, u64 image bytes, 128-byte entries
// {name[32], u64 offset, u64 size, u32 block size, u32 flags, sha256[32], 40 reserved}, the SHA-256 of bytes 0..4063 at
// 4064). It names the windows (flags 1, block 512, offsets in the image) and the hash tables of header-only policies
// (flags 3, block 4096, "<window>.vroot"). Each must lie inside its partition: the OS window in os-a, the SystemOS window
// in systemos-a, the tables in vroot-a. The GPT is how the windows are found; the manifest binds each to its image and
// table.
//
// A window's policy is the one whose image size and image SHA-256 are the window's (two are refused as ambiguous). A
// header-only policy (544 bytes: header and signature, sheng's way) takes its table from the window's .vroot object,
// and vr_open checks that table against the signed table digest exactly as for a whole envelope. A block that does not
// verify is refused (kIOReturnNotPrivileged) and counted; nothing unverified is copied out. The transport keeps no state
// of a window: a refused block refuses that request only.
//
// The table itself, with icewl_root=N (g1-root, G1 of survey/GAINS-DEEP-SCAN-2026-11-19.md): a header-only policy's
// table is still read and authenticated whole once here, but instead of wiring it forever (our OS and SystemOS tables
// are 113229824 + 22790144 bytes, ~130 MB on a 10.3 GiB machine) only a SHA-256 of each 4096-byte table page stays
// wired and read-only, and a block takes its entry from a shared LRU page cache that re-reads a table page through the
// transport and checks it against the kept page hash - UniXNU/ShengUfs@57f031c "cache verified-root table pages instead
// of wiring whole tables" (VerifiedTableCache.h:1-166, its NativeUfs.cpp configureCachedTable/vrootCacheReady/
// hashPolicyTable, ported as VrootTableCache.h). A page that does not match is not cached and refuses its blocks, so
// the verification strength is unchanged; a window whose cache mode fails for any reason falls back to the whole table
// below, because a late allocation failure must not take the root disk with it. The root authorization digest is then
// taken on first use from a fresh, re-authenticated read of the table (57f031c's cachedEnvelopeDigest). All new state is
// heap or per-window: the kernel's __DATA sits at its 2637824-byte ceiling, so icewl adds no file-scope static.
//
// First written into NativeVirtioBlock.cpp (hakios-macos 1bb5936); moved here so that UFS can carry the same windows.
#include <IOKit/IOKitKeys.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOLocks.h>
#include <IOKit/storage/IOBlockStorageDevice.h>
#include <IOKit/storage/IOStorageProtocolCharacteristics.h>
#include <IOKit/storage/IOStorageDeviceCharacteristics.h>
#include <libkern/c++/OSData.h>
#include <libkern/c++/OSDictionary.h>
#include <libkern/c++/OSString.h>
#include <pexpert/pexpert.h>
#include <libkern/crypto/sha2.h>
#include <sys/types.h>
#include <vm/vm_kern.h>
#include <vm/vm_map.h>
#include "verified_root.h"
#include "VerifiedBlockPolicy.h"
#include "VrootTableCache.h"
#include "RootWindows.h"

extern "C" {
extern const struct vr_crypto vr_xnu_crypto;
extern const uint8_t verified_root_key[];
uint32_t native_ufs_xfer_most(void);   // NativeIcelandUfs.cpp (STOR icestor_lim)
volatile uint32_t native_root_windows = 0;
volatile uint32_t native_root_window_ambiguous_policies = 0;
volatile uint32_t native_root_window_integrity_failures = 0;
volatile uint32_t native_root_window_read_failures = 0;
volatile uint64_t native_root_window_verified_blocks = 0;
volatile uint64_t native_root_window_requests = 0;
}

namespace {
constexpr uint64_t kBlock = 4096;
constexpr uint32_t kChunk = 256 * 1024;       // bytes a window reads and verifies at a time
// STOR (6 Dec 2026), the storage transfer shape on the windows' side (the kernel's side: xnu bsd/dev/hakios_iceland_ufs.c
// "the native path's transfer shape"; method UniXNU-caihong 881a079 "v110" / e529d5d "v111", breezecz, BSD-2-Clause-Patent:
// advertised transfer limits, requests cut into 256 KiB commands sent as a wave). Each part is on unless its word, or
// icestor, is 0 on the line (the kernel builds icestor=1 in). The values are this driver's, not caihong's:
//   icestor_wave  a window reads and verifies kWaveChunk (1 MiB) at a time instead of kChunk: one call of the transport,
//                 which the UFS path sends as one wave of four 256 KiB READ(16) (256 KiB = one UFSHCI PRDT entry). A
//                 window's snapshot buffer grows by 768 KiB.
//   icestor_lim   a window publishes IOMaximumByteCountRead/Write and IOMaximumBlockCountRead/Write =
//                 native_ufs_xfer_most() (NativeIcelandUfs.cpp, from the kernel's hakios_iceland_ufs_xfer_most: our UFS
//                 host's 1 MiB a command, as the owner's Linux drives this controller, or LUN 0's MAXIMUM TRANSFER LENGTH
//                 (VPD B0h) when that is less; 1 MiB on a host without the UFS unit). Without them the block layer's
//                 default is 64 MiB a request (xnu vfs_init_io_attributes: MAX_UPL_SIZE_BYTES), and one request holds this
//                 window's lock, and every other reader of the window, until all of it is read and verified. No segment
//                 or alignment limit is published: a window copies out of its snapshot (IOMemoryDescriptor::writeBytes),
//                 any buffer shape is fine.
// The windows are read-only; the same words act on the Data disk (RamBlock ice3), which carries writes too.
constexpr uint32_t kWaveChunk = 4 * kChunk;
bool storWord(const char *name)
{
  uint32_t on = 1;
  if (!PE_parse_boot_argn(name, &on, sizeof(on))) PE_parse_boot_argn("icestor", &on, sizeof(on));
  return on != 0;
}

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
// A GPT entry's UTF-16LE name against an ASCII name.
bool nameIs(const uint8_t *utf16, const char *ascii)
{
  for (unsigned i = 0; i < 36; ++i) {
    uint16_t c = static_cast<uint16_t>(utf16[2 * i] | utf16[2 * i + 1] << 8);
    if (c != static_cast<uint8_t>(ascii[i])) return false;
    if (!c) return true;
  }
  return false;
}
struct Partition { uint64_t first = 0, last = 0; bool found = false; };
struct RootEntry { char name[33]; uint64_t offset, size; uint32_t block, flags; uint8_t sha[32]; };
bool inside(const Partition &p, uint64_t offset, uint64_t size)
{
  return p.found && size && offset >= p.first * kBlock && offset + size >= offset && offset + size <= (p.last + 1) * kBlock;
}

// The shared table page cache of one transport (icewl_root=N MiB, N >= 1; 0 or absent keeps every whole table wired,
// exactly as before). Heap only: the kernel's __DATA is at its ceiling, so the provider IOService holds the one
// pointer under a property and the windows read it from there (sheng 57f031c keeps the same state in globals).
struct VrootShared {
  VrootTableCache cache = {};
  IOLock *lock = nullptr;
  uint32_t mib = 0;
  uint64_t wiredBytes = 0;
};
const char *const kVrootSharedProperty = "vroot-page-cache";

uint32_t vrootCacheMiB()
{
  uint32_t mib = 0;
  return PE_parse_boot_argn("icewl_root", &mib, sizeof(mib)) ? mib : 0;
}

// The provider's existing cache, or null.
VrootShared *vrootSharedPeek(IOService *provider)
{
  OSData *held = provider ? OSDynamicCast(OSData, provider->getProperty(kVrootSharedProperty)) : nullptr;
  if (held && held->getLength() == sizeof(void *)) {
    VrootShared *shared = nullptr;
    memcpy(&shared, held->getBytesNoCopy(), sizeof shared);
    if (shared) return shared;
  }
  return nullptr;
}

// Allocates the shared cache once, before the first window is published, and keeps it: a fill allocates nothing
// (sheng 57f031c vrootCacheReady; the pages and the entry array are kmem_alloc'd and the lock IOLockAlloc'd, so a
// page-in under memory pressure never waits on pageout or on a verified read of itself). The provider keeps the
// pointer; the cache itself is never freed, exactly as sheng's is not.
VrootShared *vrootSharedReady(IOService *provider, uint32_t mib, const char *who)
{
  if (VrootShared *shared = vrootSharedPeek(provider)) return shared;
  if (!provider || !mib || mib > UINT32_MAX / 256) return nullptr;
  const uint32_t count = mib * 256;    // table pages; one page covers 128 blocks = 512 KiB of image
  auto *shared = static_cast<VrootShared *>(IOMallocZero(sizeof(VrootShared)));
  const vm_size_t pageBytes = static_cast<vm_size_t>(count) * 4096;
  const vm_size_t entryBytes = round_page(static_cast<vm_size_t>(count) * sizeof(VrootCacheEntry));
  vm_offset_t pages = 0, entries = 0;
  if (shared && pageBytes && entryBytes &&
      kmem_alloc(kernel_map, &pages, pageBytes, static_cast<kma_flags_t>(KMA_KOBJECT | KMA_DATA),
          VM_KERN_MEMORY_SECURITY) == KERN_SUCCESS &&
      kmem_alloc(kernel_map, &entries, entryBytes, static_cast<kma_flags_t>(KMA_KOBJECT | KMA_ZERO),
          VM_KERN_MEMORY_SECURITY) == KERN_SUCCESS &&
      (shared->lock = IOLockAlloc())) {
    shared->cache.pages = reinterpret_cast<uint8_t *>(pages);
    shared->cache.entries = reinterpret_cast<VrootCacheEntry *>(entries);
    shared->cache.count = count;
    shared->mib = mib;
    shared->wiredBytes = pageBytes + entryBytes;
    OSData *holder = OSData::withBytes(&shared, sizeof shared);
    if (holder && provider->setProperty(kVrootSharedProperty, holder)) {
      holder->release();
      IOLog("RootWindows: %s: vroot page cache allocated: %u MiB = %u table pages (icewl_root)\n", who, mib, count);
      return shared;
    }
    if (holder) holder->release();
    IOLockFree(shared->lock);
  }
  if (entries) kmem_free(kernel_map, entries, entryBytes);
  if (pages) kmem_free(kernel_map, pages, pageBytes);
  if (shared) IOFree(shared, sizeof(VrootShared));
  return nullptr;
}

// What the cache's Ops need of a window: the shared lock and the transport's raw read. readPage goes straight to the
// transport - the table object is not a window, so this read never needs a verified read or an allocation (sheng 57f031c
// VrootKernelOps: "Straight to the transport"). The transport reads whole 4096-byte blocks only.
struct VrootWindowOps {
  VrootShared *shared;
  void *context;
  IOReturn (*read)(void *context, uint64_t offset, uint64_t bytes, void *destination);
  uint64_t imageBytes;
  void lock() { IOLockLock(shared->lock); }
  void unlock() { IOLockUnlock(shared->lock); }
  void sleep(void *event) { IOLockSleep(shared->lock, event, THREAD_UNINT); }
  void wakeup(void *event) { IOLockWakeup(shared->lock, event, false); }
  bool readPage(const VrootTable &table, uint64_t page, void *dst)
  {
    const uint64_t at = table.tableOffset + page * 4096;
    if (at + 4096 > imageBytes) return false;
    return !read(context, at, 4096, dst);
  }
  bool sha256(const void *data, size_t bytes, uint8_t out[32]) { return vr_xnu_crypto.sha256(data, bytes, out) != 0; }
};
}

// One window of a root image (the OS or the SystemOS disk image inside userdata) as a read-only block device of
// 512-byte sectors over [offset, offset + capacity * 512) of the userdata image, verified block by block against its
// own policy.
class NativeRootWindow : public IOBlockStorageDevice {
  OSDeclareDefaultStructors(NativeRootWindow)
  NativeRootSource source = {};
  char label[32] = {};
  char product[48] = {};
  uint64_t offset = 0;
  uint64_t capacity = 0;
  struct vr_view verified = {};
  vm_offset_t verifiedStorage = 0;
  vm_size_t verifiedStorageBytes = 0;
  // Cached table mode (icewl_root, g1-root): the whole table is not kept, only each page's hash (sheng 57f031c).
  struct VrootTable table = {};
  VrootShared *shared = nullptr;
  vm_offset_t tableHashStorage = 0, tableIndexStorage = 0;
  vm_size_t tableHashBytes = 0, tableIndexBytes = 0;
  uint64_t tableAt = 0;                  // the .vroot object's byte offset in the image
  mutable uint8_t envelopeDigest[48] = {};   // SHA-384 of header + table, from a fresh re-authenticated read
  mutable volatile bool envelopeDigestReady = false;
  unsigned char *snapshot = nullptr;    // chunk + one block: a request's bytes, read, verified, then copied out
  uint32_t chunk = kChunk;              // kChunk, or kWaveChunk (icestor_wave)
  IOLock *lock = nullptr;
  bool online() const { return source.online && source.online(source.context); }
  IOReturn readVerified(uint64_t sector, uint32_t bytes);
  bool cachedEnvelopeDigest(uint8_t out[48]) const;
  bool configureCachedTable(const uint8_t *manifest, uint64_t hashBytes, uint64_t at);
  void cachedTableUndo();
public:
  bool configure(const NativeRootSource &from, const char *name, uint64_t at, uint64_t bytes, const uint8_t imageSha[32],
                 uint64_t tableOffset, uint64_t tableBytes);
  bool authenticatesVolume(const char *, uint8_t * = nullptr) const;
  bool tableCached() const { return table.pageHashes != nullptr; }
  void free() override;
  IOReturn doEjectMedia() override { return kIOReturnUnsupported; }
  IOReturn doFormatMedia(UInt64) override { return kIOReturnNotWritable; }
  UInt32 doGetFormatCapacities(UInt64 *, UInt32) const override { return 0; }
  char *getVendorString() override { return const_cast<char *>(source.transport ? source.transport : "iceland"); }
  char *getProductString() override { return product; }
  char *getRevisionString() override { return const_cast<char *>("1.0"); }
  char *getAdditionalDeviceInfoString() override { return const_cast<char *>("userdata window, read-only"); }
  IOReturn reportBlockSize(UInt64 *value) override { *value = 512; return kIOReturnSuccess; }
  IOReturn reportEjectability(bool *value) override { *value = false; return kIOReturnSuccess; }
  IOReturn reportMaxValidBlock(UInt64 *value) override { *value = capacity - 1; return kIOReturnSuccess; }
  IOReturn reportMediaState(bool *present, bool *changed) override {
    *present = online(); if (changed) *changed = false; return kIOReturnSuccess;
  }
  IOReturn reportRemovability(bool *value) override { *value = false; return kIOReturnSuccess; }
  IOReturn reportWriteProtection(bool *value) override { *value = true; return kIOReturnSuccess; }
  IOReturn doSynchronizeCache() override { return online() ? kIOReturnSuccess : kIOReturnNotReady; }
  IOReturn doSynchronize(UInt64, UInt64, IOOptionBits) override { return doSynchronizeCache(); }
  IOReturn getWriteCacheState(bool *value) override { *value = false; return kIOReturnSuccess; }
  IOReturn setWriteCacheState(bool) override { return kIOReturnUnsupported; }
  IOReturn doAsyncReadWrite(IOMemoryDescriptor *, UInt64, UInt64, IOStorageAttributes *, IOStorageCompletion *) override;
};
OSDefineMetaClassAndStructors(NativeRootWindow, IOBlockStorageDevice)

bool NativeRootWindow::configure(const NativeRootSource &from, const char *name, uint64_t at, uint64_t bytes,
                                 const uint8_t imageSha[32], uint64_t tableOffset, uint64_t tableBytes)
{
  if (!from.read || !from.online || !bytes || (at & (kBlock - 1)) || (bytes & (kBlock - 1))) return false;
  source = from;
  strlcpy(label, name, sizeof(label));
  snprintf(product, sizeof(product), "%s root window %s", source.transport ? source.transport : "iceland", label);
  offset = at;
  capacity = bytes / 512;
  if (!verified_root_policy_count || verified_root_policy_count > 16) return false;
  const uint8_t *manifest = nullptr;
  uint64_t manifestBytes = 0;
  for (uint64_t index = 0; index < verified_root_policy_count; ++index) {
    const auto &policy = verified_root_policies[index];
    if (!policy.manifest || policy.manifestBytes < VR_HEADER_BYTES + VR_SIGNATURE_BYTES) return false;
    // the header: image bytes at 24, block count at 32, image SHA-256 at 56
    if (le64(policy.manifest + 24) != bytes || memcmp(policy.manifest + 56, imageSha, 32)) continue;
    if (manifest) {
      __atomic_fetch_add(&native_root_window_ambiguous_policies, 1, __ATOMIC_RELAXED);
      return false;
    }
    manifest = policy.manifest;
    manifestBytes = policy.manifestBytes;
  }
  if (!manifest) return false;
  const uint64_t blocks = le64(manifest + 32);
  const uint64_t head = VR_HEADER_BYTES + VR_SIGNATURE_BYTES;
  if (blocks > (UINT64_MAX - head) / 32) return false;
  const uint64_t envelope = head + blocks * 32;
  const bool headerOnly = manifestBytes == head;
  if (headerOnly ? tableBytes != blocks * 32 || !tableBytes : manifestBytes != envelope) return false;
  // icewl_root (g1-root): a header-only policy keeps only its table pages' hashes wired and serves the entries from
  // the shared page cache. Any failure inside falls back to the whole table below - the window is the OS/SystemOS
  // root storage, and a late allocation failure must not take the root disk with it (the winid comment says the same).
  shared = vrootSharedPeek(source.provider);
  if (!(headerOnly && shared && configureCachedTable(manifest, blocks * 32, tableOffset))) {
    shared = nullptr;
    vm_size_t storageBytes = round_page(static_cast<vm_size_t>(envelope));
    if (storageBytes < envelope) return false;
    verifiedStorageBytes = storageBytes + 4096;
    if (kmem_alloc(kernel_map, &verifiedStorage, verifiedStorageBytes,
        static_cast<kma_flags_t>(KMA_KOBJECT | KMA_DATA), VM_KERN_MEMORY_SECURITY) != KERN_SUCCESS) {
      verifiedStorage = 0;
      return false;
    }
    auto *storage = reinterpret_cast<uint8_t *>(verifiedStorage);
    memcpy(storage, manifest, headerOnly ? head : envelope);
    if (headerOnly) {
      // the table in whole blocks: all but a short last block straight in, that block through a bounce
      const uint64_t whole = tableBytes & ~(kBlock - 1), tail = tableBytes - whole;
      if (whole && source.read(source.context, tableOffset, whole, storage + head)) return false;
      if (tail) {
        auto *bounce = static_cast<uint8_t *>(IOMallocZero(kBlock));
        bool good = bounce && !source.read(source.context, tableOffset + whole, kBlock, bounce);
        if (good) memcpy(storage + head + whole, bounce, tail);
        if (bounce) IOFree(bounce, kBlock);
        if (!good) return false;
      }
    }
    auto *key = storage + storageBytes;
    memcpy(key, verified_root_key, VR_KEY_BYTES);
    if (vm_map_protect(kernel_map, verifiedStorage, verifiedStorage + verifiedStorageBytes,
        VM_PROT_READ, TRUE) != KERN_SUCCESS) return false;
    if (vr_open(storage, envelope, key, 1, &vr_xnu_crypto, &verified) != VR_OK || verified.image_bytes != bytes) return false;
  }
  /*
   * winid=1 (w8-gains, G2 of survey/GAINS-DEEP-SCAN-2026-11-19.md): these windows are the device's own internal
   * storage. Without the protocol characteristics macOS Disk Arbitration defers their mounts until login and can
   * unmount the App cryptex while the desktop session starts (UniXNU/ShengUfs@a454768, NativeUfs.cpp:2407-2419:
   * the same two keys on its verified UFS windows, "keeps macOS Disk Arbitration from deferring their mounts until
   * login or unmounting the App cryptex"; its timed-boot capture had the App cryptex mounted in every snapshot).
   * The medium is flash: IOMediaBSDClient answers DKIOCISSOLIDSTATE from the Device Characteristics dictionary
   * found from any media above this device, without it XNU treats the disk as rotating (throttle periods,
   * read-ahead and page-in cluster sizes, the mount's MNTK_SSD) - the same dictionary NativeRamBlock sets for the
   * Data disk. Off by default: without the boot argument a window publishes no dictionary, exactly as before; and
   * where sheng refuses to start the device when the dictionaries do not allocate, this window stays published
   * either way - it is the OS/SystemOS root storage, and a late allocation failure must not take the root disk
   * with it.
   */
  uint32_t winid = 0;
  if (PE_parse_boot_argn("winid", &winid, sizeof(winid)) && winid == 1) {
    OSDictionary *protocol = OSDictionary::withCapacity(2);
    OSString *location = OSString::withCString(kIOPropertyInternalKey);
    OSString *interconnect = OSString::withCString(kIOPropertyPhysicalInterconnectTypeVirtual);
    if (protocol && location && interconnect &&
        protocol->setObject(kIOPropertyPhysicalInterconnectLocationKey, location) &&
        protocol->setObject(kIOPropertyPhysicalInterconnectTypeKey, interconnect) &&
        setProperty(kIOPropertyProtocolCharacteristicsKey, protocol)) {
      IOLog("RootWindows: %s: window %s identified as internal virtual storage (winid=1)\n",
            source.transport ? source.transport : "iceland", label);
    }
    OSSafeReleaseNULL(interconnect);
    OSSafeReleaseNULL(location);
    OSSafeReleaseNULL(protocol);
    OSDictionary *characteristics = OSDictionary::withCapacity(1);
    OSString *medium = OSString::withCString(kIOPropertyMediumTypeSolidStateKey);
    if (characteristics && medium && characteristics->setObject(kIOPropertyMediumTypeKey, medium)) {
      setProperty(kIOPropertyDeviceCharacteristicsKey, characteristics);
    }
    OSSafeReleaseNULL(medium);
    OSSafeReleaseNULL(characteristics);
  }
  if (storWord("icestor_lim")) {
    const uint64_t most = native_ufs_xfer_most() & ~uint64_t(kBlock - 1);
    if (most) {
      setProperty(kIOMaximumByteCountReadKey, most, 64);
      setProperty(kIOMaximumByteCountWriteKey, most, 64);
      setProperty(kIOMaximumBlockCountReadKey, most / 512, 64);
      setProperty(kIOMaximumBlockCountWriteKey, most / 512, 64);
    }
  }
  chunk = storWord("icestor_wave") ? kWaveChunk : kChunk;
  lock = IOLockAlloc();
  snapshot = static_cast<unsigned char *>(IOMalloc(chunk + kBlock));
  return lock && snapshot;
}

// Releases whatever a failed configureCachedTable left behind, so configure's whole-table fallback starts clean.
// The success path keeps everything: the header page, the page hashes and the index stay until free().
void NativeRootWindow::cachedTableUndo()
{
  if (tableHashStorage) { kmem_free(kernel_map, tableHashStorage, tableHashBytes); tableHashStorage = 0; }
  tableHashBytes = 0;
  if (tableIndexStorage) { kmem_free(kernel_map, tableIndexStorage, tableIndexBytes); tableIndexStorage = 0; }
  tableIndexBytes = 0;
  if (verifiedStorage) { kmem_free(kernel_map, verifiedStorage, verifiedStorageBytes); verifiedStorage = 0; }
  verifiedStorageBytes = 0;
  verified = {};
  table = {};
  tableAt = 0;
}

/*
 * A header-only policy without its whole table in memory (icewl_root, sheng 57f031c NativeUfsBlock::configureCachedTable):
 * the signed header is authenticated alone (vr_open_header), the table object is read once through the transport in
 * pieces and hashed whole against the digest the header carries (the same field vr_open checks), and only a SHA-256 of
 * each table page is kept, wired and read-only. The window keeps no table bytes at all after this returns: every block
 * verification takes its entry from the shared page cache (VrootTableCache.h).
 */
bool NativeRootWindow::configureCachedTable(const uint8_t *manifest, uint64_t hashBytes, uint64_t at)
{
  const uint64_t head = VR_HEADER_BYTES + VR_SIGNATURE_BYTES;
  const uint64_t pages = (hashBytes + kBlock - 1) / kBlock;
  if (!hashBytes || pages > UINT32_MAX) return false;
  // the signed header and the anchor key share one read-only page (sheng: kSigned + VR_KEY_BYTES <= 4096)
  verifiedStorageBytes = kBlock;
  if (kmem_alloc(kernel_map, &verifiedStorage, verifiedStorageBytes,
      static_cast<kma_flags_t>(KMA_KOBJECT | KMA_DATA | KMA_ZERO), VM_KERN_MEMORY_SECURITY) != KERN_SUCCESS) {
    verifiedStorage = 0;
    return false;
  }
  auto *header = reinterpret_cast<uint8_t *>(verifiedStorage);
  memcpy(header, manifest, head);
  auto *key = header + kBlock - VR_KEY_BYTES;
  memcpy(key, verified_root_key, VR_KEY_BYTES);
  if (vr_open_header(header, head, key, 1, &vr_xnu_crypto, &verified) != VR_OK || verified.image_bytes != capacity * 512 ||
      verified.block_count * 32 != hashBytes) {
    cachedTableUndo();
    return false;
  }
  tableHashBytes = round_page(static_cast<vm_size_t>(pages * 32));
  tableIndexBytes = round_page(static_cast<vm_size_t>(pages * sizeof(uint32_t)));
  if (tableHashBytes < pages * 32 || tableIndexBytes < pages * sizeof(uint32_t) ||
      kmem_alloc(kernel_map, &tableHashStorage, tableHashBytes,
          static_cast<kma_flags_t>(KMA_KOBJECT | KMA_DATA), VM_KERN_MEMORY_SECURITY) != KERN_SUCCESS ||
      kmem_alloc(kernel_map, &tableIndexStorage, tableIndexBytes,
          static_cast<kma_flags_t>(KMA_KOBJECT | KMA_ZERO), VM_KERN_MEMORY_SECURITY) != KERN_SUCCESS) {
    cachedTableUndo();
    return false;
  }
  auto *pageHashes = reinterpret_cast<uint8_t *>(tableHashStorage);
  auto *scratch = static_cast<uint8_t *>(IOMalloc(kChunk));
  if (!scratch) { cachedTableUndo(); return false; }
  // one pass over the table: whole-table SHA-256 (against the signed digest) and page-by-page SHA-256, from the
  // same bytes of one read (sheng hashPolicyTable, with the envelope hash taken later from a fresh read instead)
  SHA256_CTX whole;
  SHA256_Init(&whole);
  uint64_t done = 0;
  bool good = true;
  while (good && done < hashBytes) {
    const uint64_t left = hashBytes - done;
    uint64_t want = left > kChunk ? kChunk : (left + kBlock - 1) & ~(kBlock - 1);
    if (at + done + want > source.imageBytes) { good = false; break; }
    if (source.read(source.context, at + done, static_cast<uint32_t>(want), scratch)) { good = false; break; }
    // the whole-table hash covers exactly the table: a short last read rounded up to the transport's whole blocks
    // carries table bytes plus whatever follows them, and only the table is authenticated
    SHA256_Update(&whole, scratch, static_cast<size_t>(left < want ? left : want));
    for (uint64_t pageAt = 0; pageAt < want; pageAt += kBlock) {
      if (done + pageAt >= hashBytes) break;
      const uint64_t pageLeft = hashBytes - (done + pageAt);
      const size_t length = pageLeft < kBlock ? static_cast<size_t>(pageLeft) : kBlock;
      if (vr_xnu_crypto.sha256(scratch + pageAt, length, pageHashes + (done + pageAt) / kBlock * 32) == 0) {
        good = false;
        break;
      }
    }
    done += want;
  }
  uint8_t digest[32];
  SHA256_Final(digest, &whole);
  IOFree(scratch, kChunk);
  // the table digest the signed header carries (header + 88), the field vr_open checks for a whole envelope
  if (!good || !vrootSame(digest, manifest + 88, 32) ||
      vm_map_protect(kernel_map, tableHashStorage, tableHashStorage + tableHashBytes, VM_PROT_READ, TRUE) != KERN_SUCCESS) {
    cachedTableUndo();
    return false;
  }
  table.pageHashes = pageHashes;
  table.where = reinterpret_cast<uint32_t *>(tableIndexStorage);
  table.tableBytes = hashBytes;
  table.pages = pages;
  table.tableOffset = at;
  tableAt = at;
  IOLog("RootWindows: %s: window %s: table page-cached: %llu pages, hashes %llu B + index %llu B wired, not %llu B "
        "(icewl_root)\n", source.transport ? source.transport : "iceland", label, (unsigned long long)pages,
        (unsigned long long)tableHashBytes, (unsigned long long)tableIndexBytes, (unsigned long long)hashBytes);
  return true;
}

// A verified view's volume UUID against `uuid`, and the SHA-384 of its authenticated envelope.
bool NativeRootWindow::authenticatesVolume(const char *uuid, uint8_t *manifestDigest) const
{
  if (!uuid || !verifiedStorage || !(verified.hashes || (shared && table.pageHashes)) || !snapshot || !online()) return false;
  static const char hex[] = "0123456789ABCDEF";
  char expected[37];
  unsigned at = 0;
  for (unsigned i = 0; i < 16; ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10) expected[at++] = '-';
    expected[at++] = hex[verified.volume_uuid[i] >> 4];
    expected[at++] = hex[verified.volume_uuid[i] & 15];
  }
  expected[at] = 0;
  if (strcmp(uuid, expected)) return false;
  if (manifestDigest) {
    // cached mode: the table is not in memory, so the digest comes from a fresh read that is authenticated again
    // against the signed digest before its bytes are hashed (sheng 57f031c cachedEnvelopeDigest: "taken on first use
    // from a fresh, re-authenticated read of the table"). The bring-up pass proved the same bytes once; this proves
    // the table as it stands now.
    if (!verified.hashes) {
      if (!cachedEnvelopeDigest(manifestDigest)) return false;
    } else {
      // Hash only the authenticated envelope, excluding allocation padding and key.
      const uint64_t bytes = VR_HEADER_BYTES + VR_SIGNATURE_BYTES + verified.block_count * 32;
      SHA384_CTX context;
      SHA384_Init(&context);
      SHA384_Update(&context, reinterpret_cast<const void *>(verifiedStorage), bytes);
      SHA384_Final(manifestDigest, &context);
    }
  }
  return true;
}

// The SHA-384 of the signed header followed by the whole table, from one fresh read of the table through the
// transport, taken once and kept in the window (sheng 57f031c cachedEnvelopeDigest). Thread context only: the buffer
// is this query's own, never the bring-up scratch, and concurrent first queries just compute it twice.
bool NativeRootWindow::cachedEnvelopeDigest(uint8_t out[48]) const
{
  if (!envelopeDigestReady) {
    auto *buffer = static_cast<uint8_t *>(IOMalloc(kChunk));
    if (!buffer) return false;
    const uint8_t *header = reinterpret_cast<const uint8_t *>(verifiedStorage);
    SHA256_CTX whole;
    SHA384_CTX outer;
    SHA256_Init(&whole);
    SHA384_Init(&outer);
    SHA384_Update(&outer, header, VR_HEADER_BYTES + VR_SIGNATURE_BYTES);
    bool good = true;
    uint64_t done = 0;
    while (good && done < table.tableBytes) {
      const uint64_t left = table.tableBytes - done;
      uint64_t want = left > kChunk ? kChunk : (left + kBlock - 1) & ~(kBlock - 1);
      if (table.tableOffset + done + want > source.imageBytes ||
          source.read(source.context, table.tableOffset + done, static_cast<uint32_t>(want), buffer)) { good = false; break; }
      SHA256_Update(&whole, buffer, static_cast<size_t>(left < want ? left : want));
      SHA384_Update(&outer, buffer, static_cast<size_t>(left < want ? left : want));
      done += want;
    }
    uint8_t digest[32], envelope[48];
    SHA256_Final(digest, &whole);
    SHA384_Final(envelope, &outer);
    IOFree(buffer, kChunk);
    if (!good || !vrootSame(digest, header + 88, 32)) return false;
    memcpy(envelopeDigest, envelope, sizeof envelope);
    __atomic_store_n(&envelopeDigestReady, true, __ATOMIC_RELEASE);
  }
  memcpy(out, envelopeDigest, 48);
  return true;
}

// [sector, sector + bytes / 512) of the window into the start of `snapshot`, every block it touches verified first.
// The caller holds `lock`.
IOReturn NativeRootWindow::readVerified(uint64_t sector, uint32_t bytes)
{
  if (!bytes || bytes > chunk || (bytes & 511) || sector >= capacity || bytes / 512 > capacity - sector)
    return kIOReturnBadArgument;
  // cached mode without its shared cache cannot happen (configure pairs them), but never dereference on trust
  if (!verified.hashes && !shared) return kIOReturnNotReady;
  const uint64_t begin = sector * 512, end = begin + bytes;
  const uint64_t alignedBegin = begin & ~(kBlock - 1);
  const uint64_t alignedEnd = (end + kBlock - 1) & ~(kBlock - 1);   // <= capacity * 512: windows are whole blocks
  const uint32_t span = static_cast<uint32_t>(alignedEnd - alignedBegin);
  IOReturn status = source.read(source.context, offset + alignedBegin, span, snapshot);
  if (status) {
    __atomic_fetch_add(&native_root_window_read_failures, 1, __ATOMIC_RELAXED);
    return status;
  }
  // cached mode: the entry of each block comes from the shared page cache (a fill re-reads its table page through
  // the transport and checks it against the kept page hash); whole mode: from the wired table, as before
  VrootWindowOps ops = { shared, source.context, source.read, source.imageBytes };
  for (uint32_t at = 0; at < span; at += kBlock) {
    const uint64_t index = (alignedBegin + at) / kBlock;
    const int verdict = verified.hashes
        ? vr_verify_block(&verified, index, snapshot + at, kBlock, &vr_xnu_crypto)
        : vrootVerifyBlock(shared->cache, ops, table, verified, index, snapshot + at, kBlock, &vr_xnu_crypto);
    if (verdict != VR_OK) {
      __atomic_fetch_add(&native_root_window_integrity_failures, 1, __ATOMIC_RELAXED);
      bzero(snapshot, span);
      return kIOReturnNotPrivileged;
    }
    __atomic_fetch_add(&native_root_window_verified_blocks, 1, __ATOMIC_RELAXED);
  }
  if (begin != alignedBegin) memmove(snapshot, snapshot + (begin - alignedBegin), bytes);
  return kIOReturnSuccess;
}

IOReturn NativeRootWindow::doAsyncReadWrite(IOMemoryDescriptor *buffer, UInt64 block, UInt64 count,
                                            IOStorageAttributes *, IOStorageCompletion *completion)
{
  if (!snapshot || !lock || !buffer || !completion || !completion->action || !count || block >= capacity ||
      count > capacity - block || buffer->getLength() < count * 512) return kIOReturnBadArgument;
  if (buffer->getDirection() != kIODirectionIn) return kIOReturnNotWritable;
  uint64_t actual = 0;
  IOReturn result = kIOReturnNotReady;
  IOLockLock(lock);
  __atomic_fetch_add(&native_root_window_requests, 1, __ATOMIC_RELAXED);
  while (online() && actual < count * 512) {
    uint32_t bytes = static_cast<uint32_t>(count * 512 - actual > chunk ? chunk : count * 512 - actual);
    result = readVerified(block + actual / 512, bytes);
    if (result) break;
    if (buffer->writeBytes(actual, snapshot, bytes) != bytes) {
      result = kIOReturnIOError;
      break;
    }
    actual += bytes;
  }
  IOLockUnlock(lock);
  completion->action(completion->target, completion->parameter, result, actual);
  return kIOReturnSuccess;
}

void NativeRootWindow::free()
{
  if (shared && table.pageHashes) {
    // no request may use this table any more: forget its cached pages before its storage goes (sheng vrootTableDrop)
    VrootWindowOps ops = { shared, source.context, source.read, source.imageBytes };
    vrootTableDrop(shared->cache, ops, table);
  }
  if (snapshot) { IOFree(snapshot, chunk + kBlock); snapshot = nullptr; }
  if (lock) { IOLockFree(lock); lock = nullptr; }
  if (tableHashStorage) { kmem_free(kernel_map, tableHashStorage, tableHashBytes); tableHashStorage = 0; }
  if (tableIndexStorage) { kmem_free(kernel_map, tableIndexStorage, tableIndexBytes); tableIndexStorage = 0; }
  if (verifiedStorage) { kmem_free(kernel_map, verifiedStorage, verifiedStorageBytes); verifiedStorage = 0; }
  IOBlockStorageDevice::free();
}

extern "C" int native_root_window_authenticates(IOService *provider, const char *uuid, uint8_t *manifestDigest)
{
  NativeRootWindow *window = OSDynamicCast(NativeRootWindow, provider);
  if (!window) return -1;
  return window->authenticatesVolume(uuid, manifestDigest) ? 1 : 0;
}

extern "C" unsigned native_root_windows_start(const NativeRootSource *source)
{
  if (!source || !source->provider || !source->read || !source->online) return 0;
  const char *who = source->transport ? source->transport : "transport";
  const uint64_t imageBytes = source->imageBytes;
  auto *header = static_cast<uint8_t *>(IOMallocZero(kBlock));
  auto *entries = static_cast<uint8_t *>(IOMallocZero(4 * kBlock));
  auto *root = static_cast<uint8_t *>(IOMallocZero(kBlock));
  const char *why = nullptr;
  unsigned published = 0;
  Partition osPart, systemPart, vrootPart, appPart;   // app-a (APP1): optional, the App cryptex's window
  RootEntry list[8] = {};
  unsigned count = 0;
  do {
    if (!header || !entries || !root) { why = "no memory"; break; }
    if (imageBytes < 16 * kBlock || source->read(source->context, kBlock, kBlock, header)) { why = "block 1 unreadable"; break; }
    if (memcmp(header, "EFI PART", 8) || le32(header + 12) != 92) { why = "no GPT header in block 1"; break; }
    uint8_t copy[92];
    memcpy(copy, header, sizeof(copy));
    bzero(copy + 16, 4);
    if (crc32Le(copy, sizeof(copy)) != le32(header + 16) || le64(header + 24) != 1 || le64(header + 72) != 2 ||
        le32(header + 80) != 128 || le32(header + 84) != 128) { why = "GPT header refused"; break; }
    if (source->read(source->context, 2 * kBlock, 4 * kBlock, entries) ||
        crc32Le(entries, 4 * kBlock) != le32(header + 88)) {
      why = "GPT entries refused";
      break;
    }
    for (unsigned i = 0; i < 128; ++i) {
      const uint8_t *e = entries + 128 * i;
      Partition *p = nameIs(e + 56, "os-a") ? &osPart : nameIs(e + 56, "systemos-a") ? &systemPart :
                     nameIs(e + 56, "vroot-a") ? &vrootPart : nameIs(e + 56, "app-a") ? &appPart : nullptr;
      if (!p) continue;
      p->first = le64(e + 32);
      p->last = le64(e + 40);
      p->found = p->first <= p->last && p->last < imageBytes / kBlock;
    }
    if (!osPart.found || !systemPart.found || !vrootPart.found) { why = "no os-a, systemos-a or vroot-a"; break; }
    if (source->read(source->context, vrootPart.first * kBlock, kBlock, root) || memcmp(root, "SHNGROOT", 8) ||
        le32(root + 8) != 2 || le32(root + 12) > 8) { why = "no SHNGROOT version 2 manifest in vroot-a"; break; }
    uint8_t digest[32];
    SHA256_CTX context;
    SHA256_Init(&context);
    SHA256_Update(&context, root, 4064);
    SHA256_Final(digest, &context);
    if (memcmp(digest, root + 4064, 32)) { why = "the SHNGROOT manifest's hash"; break; }
    count = le32(root + 12);
    for (unsigned i = 0; i < count; ++i) {
      const uint8_t *e = root + 24 + 128 * i;
      memcpy(list[i].name, e, 32);
      list[i].name[32] = 0;
      list[i].offset = le64(e + 32);
      list[i].size = le64(e + 40);
      list[i].block = le32(e + 48);
      list[i].flags = le32(e + 52);
      memcpy(list[i].sha, e + 56, 32);
    }
  } while (false);
  if (!why) {
    // icewl_root (g1-root): allocate the shared table page cache before any window is published, so a fill never
    // allocates (sheng 57f031c vrootCacheReady). A failure logs and leaves the whole tables wired, exactly as
    // without the boot argument: the root storage must still come up.
    if (const uint32_t mib = vrootCacheMiB()) {
      if (!vrootSharedReady(source->provider, mib, who)) {
        IOLog("RootWindows: %s: the icewl_root=%u page cache did not allocate: whole tables stay wired\n", who, mib);
      }
    }
    IOLog("RootWindows: %s: %llu-byte userdata image, GPT os-a %llu..%llu, systemos-a %llu..%llu, vroot-a %llu..%llu "
          "(4096-byte blocks), SHNGROOT with %u entries\n", who, (unsigned long long)imageBytes,
          (unsigned long long)osPart.first, (unsigned long long)osPart.last, (unsigned long long)systemPart.first,
          (unsigned long long)systemPart.last, (unsigned long long)vrootPart.first, (unsigned long long)vrootPart.last, count);
    for (unsigned i = 0; i < count; ++i) {
      if (list[i].flags != 1 || list[i].block != 512) continue;
      // App: Cryptex1,AppOS (Safari) in app-a, UniXNU's third userdata window (profile [userdata] windows, "App");
      // without an app-a partition (every image before install-7.4) it is refused here like any misplaced window
      const Partition *part = !strcmp(list[i].name, "OS") ? &osPart : !strcmp(list[i].name, "SystemOS") ? &systemPart :
                              !strcmp(list[i].name, "App") ? &appPart : nullptr;
      if (!part || !inside(*part, list[i].offset, list[i].size) || (list[i].offset & (kBlock - 1)) ||
          (list[i].size & (kBlock - 1))) {
        IOLog("RootWindows: %s: window %s refused: not inside its partition\n", who, list[i].name);
        continue;
      }
      char tableName[40];
      snprintf(tableName, sizeof(tableName), "%s.vroot", list[i].name);
      uint64_t tableOffset = 0, tableBytes = 0;
      for (unsigned j = 0; j < count; ++j) {
        if (list[j].flags == 3 && list[j].block == 4096 && !strcmp(list[j].name, tableName) &&
            inside(vrootPart, list[j].offset, list[j].size) && !(list[j].offset & (kBlock - 1))) {
          tableOffset = list[j].offset;
          tableBytes = list[j].size;
        }
      }
      NativeRootWindow *window = OSTypeAlloc(NativeRootWindow);
      bool ok = window && window->init(nullptr) &&
                window->configure(*source, list[i].name, list[i].offset, list[i].size, list[i].sha, tableOffset,
                                  tableBytes) &&
                window->attach(source->provider);
      if (ok && !window->start(source->provider)) {
        window->detach(source->provider);
        ok = false;
      }
      if (!ok) {
        IOLog("RootWindows: %s: window %s refused: no policy of its size and image SHA-256, or its table did not "
              "verify\n", who, list[i].name);
        OSSafeReleaseNULL(window);
        continue;
      }
      window->registerService();
      IOLog("RootWindows: %s: window %s: %llu bytes at %#llx of userdata, %s policy, table %llu bytes%s%s\n", who,
            list[i].name, (unsigned long long)list[i].size, (unsigned long long)list[i].offset,
            tableBytes ? "header-only" : "whole", (unsigned long long)tableBytes,
            tableBytes ? " from vroot-a" : "", window->tableCached() ? ", page-cached (icewl_root)" : "");
      window->release();
      ++published;
      __atomic_fetch_add(&native_root_windows, 1, __ATOMIC_RELAXED);
    }
  } else {
    IOLog("RootWindows: %s: no root windows in the %llu-byte disk: %s\n", who, (unsigned long long)imageBytes, why);
  }
  if (header) IOFree(header, kBlock);
  if (entries) IOFree(entries, 4 * kBlock);
  if (root) IOFree(root, kBlock);
  return published;
}
