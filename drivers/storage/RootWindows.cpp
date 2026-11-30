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
// First written into NativeVirtioBlock.cpp (hakios-macos 1bb5936); moved here so that UFS can carry the same windows.
#include <IOKit/IOLib.h>
#include <IOKit/storage/IOBlockStorageDevice.h>
#include <libkern/crypto/sha2.h>
#include <sys/types.h>
#include <vm/vm_kern.h>
#include <vm/vm_map.h>
#include "verified_root.h"
#include "VerifiedBlockPolicy.h"
#include "RootWindows.h"

extern "C" {
extern const struct vr_crypto vr_xnu_crypto;
extern const uint8_t verified_root_key[];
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
  unsigned char *snapshot = nullptr;    // kChunk + one block: a request's bytes, read, verified, then copied out
  IOLock *lock = nullptr;
  bool online() const { return source.online && source.online(source.context); }
  IOReturn readVerified(uint64_t sector, uint32_t bytes);
public:
  bool configure(const NativeRootSource &from, const char *name, uint64_t at, uint64_t bytes, const uint8_t imageSha[32],
                 uint64_t tableOffset, uint64_t tableBytes);
  bool authenticatesVolume(const char *, uint8_t * = nullptr) const;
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
  lock = IOLockAlloc();
  snapshot = static_cast<unsigned char *>(IOMalloc(kChunk + kBlock));
  return lock && snapshot;
}

// A verified view's volume UUID against `uuid`, and the SHA-384 of its authenticated envelope.
bool NativeRootWindow::authenticatesVolume(const char *uuid, uint8_t *manifestDigest) const
{
  if (!uuid || !verifiedStorage || !verified.hashes || !snapshot || !online()) return false;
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
    // Hash only the authenticated envelope, excluding allocation padding and key.
    const uint64_t bytes = VR_HEADER_BYTES + VR_SIGNATURE_BYTES + verified.block_count * 32;
    SHA384_CTX context;
    SHA384_Init(&context);
    SHA384_Update(&context, reinterpret_cast<const void *>(verifiedStorage), bytes);
    SHA384_Final(manifestDigest, &context);
  }
  return true;
}

// [sector, sector + bytes / 512) of the window into the start of `snapshot`, every block it touches verified first.
// The caller holds `lock`.
IOReturn NativeRootWindow::readVerified(uint64_t sector, uint32_t bytes)
{
  if (!bytes || bytes > kChunk || (bytes & 511) || sector >= capacity || bytes / 512 > capacity - sector)
    return kIOReturnBadArgument;
  const uint64_t begin = sector * 512, end = begin + bytes;
  const uint64_t alignedBegin = begin & ~(kBlock - 1);
  const uint64_t alignedEnd = (end + kBlock - 1) & ~(kBlock - 1);   // <= capacity * 512: windows are whole blocks
  const uint32_t span = static_cast<uint32_t>(alignedEnd - alignedBegin);
  IOReturn status = source.read(source.context, offset + alignedBegin, span, snapshot);
  if (status) {
    __atomic_fetch_add(&native_root_window_read_failures, 1, __ATOMIC_RELAXED);
    return status;
  }
  for (uint32_t at = 0; at < span; at += kBlock) {
    if (vr_verify_block(&verified, (alignedBegin + at) / kBlock, snapshot + at, kBlock, &vr_xnu_crypto) != VR_OK) {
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
    uint32_t bytes = static_cast<uint32_t>(count * 512 - actual > kChunk ? kChunk : count * 512 - actual);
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
  if (snapshot) { IOFree(snapshot, kChunk + kBlock); snapshot = nullptr; }
  if (lock) { IOLockFree(lock); lock = nullptr; }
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
  Partition osPart, systemPart, vrootPart;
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
                     nameIs(e + 56, "vroot-a") ? &vrootPart : nullptr;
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
    IOLog("RootWindows: %s: %llu-byte userdata image, GPT os-a %llu..%llu, systemos-a %llu..%llu, vroot-a %llu..%llu "
          "(4096-byte blocks), SHNGROOT with %u entries\n", who, (unsigned long long)imageBytes,
          (unsigned long long)osPart.first, (unsigned long long)osPart.last, (unsigned long long)systemPart.first,
          (unsigned long long)systemPart.last, (unsigned long long)vrootPart.first, (unsigned long long)vrootPart.last, count);
    for (unsigned i = 0; i < count; ++i) {
      if (list[i].flags != 1 || list[i].block != 512) continue;
      const Partition *part = !strcmp(list[i].name, "OS") ? &osPart : !strcmp(list[i].name, "SystemOS") ? &systemPart : nullptr;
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
      IOLog("RootWindows: %s: window %s: %llu bytes at %#llx of userdata, %s policy, table %llu bytes%s\n", who,
            list[i].name, (unsigned long long)list[i].size, (unsigned long long)list[i].offset,
            tableBytes ? "header-only" : "whole", (unsigned long long)tableBytes, tableBytes ? " from vroot-a" : "");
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
