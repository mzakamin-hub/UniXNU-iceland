// SPDX-License-Identifier: BSD-2-Clause-Patent
// iceland's root windows (plan S8-1, MACOS-REPLACES-BLISSROM.md section 3, D-S8a): the OS and SystemOS images inside
// the macOS image of userdata (base/tools/iceland/mk-userdata.py), published as verified, read-only block devices over
// whatever reads that image: VirtIO in QEMU (NativeVirtioBlock.cpp), UFS on the tablet (NativeIcelandUfs.cpp).
#pragma once
#include <IOKit/IOService.h>

// What the windows need of their transport.
struct NativeRootSource {
  IOService *provider;      // the windows attach to it
  void *context;
  // Raw, unverified bytes [offset, offset + bytes) of the userdata image into kernel memory. The windows ask only for
  // whole 4096-byte blocks (offset and bytes multiples of 4096). The transport serialises its own commands.
  IOReturn (*read)(void *context, uint64_t offset, uint64_t bytes, void *destination);
  bool (*online)(void *context);
  uint64_t imageBytes;      // the userdata image (the partition)
  const char *transport;    // "VirtIO", "UFS": logs and the device strings
};

extern "C" {
// Find the windows (the inner GPT and vroot-a's SHNGROOT manifest), match each to its policy and publish it; the number
// of windows published. Runs in the caller's thread; the caller keeps `source->provider` alive.
unsigned native_root_windows_start(const NativeRootSource *source);
// -1 when `provider` is not a root window; else 1 when its signed volume UUID is `uuid` (and the SHA-384 of its
// authenticated envelope is written to `manifestDigest`, when given), 0 when not.
int native_root_window_authenticates(IOService *provider, const char *uuid, uint8_t *manifestDigest);
extern volatile uint32_t native_root_windows;
extern volatile uint32_t native_root_window_ambiguous_policies;
extern volatile uint32_t native_root_window_integrity_failures;
extern volatile uint32_t native_root_window_read_failures;
extern volatile uint64_t native_root_window_verified_blocks;
extern volatile uint64_t native_root_window_requests;
}
