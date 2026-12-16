# Building

This port is built on a Linux host with a cross toolchain for arm64e and Apple's open source xnu. Nothing Apple
ships in binary form is in this repository; each build takes those inputs from your own copies.

## 1. Kernel sources

```sh
scripts/apply-xnu.sh ../xnu-iceland            # the install-7.16r5e kernel (inst17r5e 0bb87668)
```

The script fetches xnu-12377.121.6, applies the hakios-arm64e-dada kernel patch (commit 85896d8, SHA-256 pinned),
copies `drivers/xnu/` in and applies `patches/xnu-12377/series` with `git apply`. The patches are independent of
each other (each file belongs to exactly one patch); some of them remove base files the kernel no longer uses.

## 2. Build environment

The build environment is HakiOS's (`base/` of [hakios-arm64e-dada](https://github.com/superboyyy/hakios-arm64e-dada))
with `patches/hakios/` applied: `xnu-build.sh` (macOS target: `ICELAND_OS=macos`), the toolchain wrappers
(`tools/host/xnu-clang-ld956`, `tools/host/xnu-clang++-ld956`), the source-built corecrypto (`tools/corecrypto/`) and
the arm64e libpthread kext archive (`tools/host/build-pthread-macos.sh`). Since K5 (5 Dec 2026) the macOS kernel has
its own machine config, `ICELAND` (`drivers/xnu/config/MASTER.arm64.iceland`: Mac sizing and the MacOSX code-signing
options; it was BCM2837 before), built as `ARCH_CONFIGS=ARM64 KERNEL_CONFIGS=DEVELOPMENT` with `-DXNU_TARGET_OS_OSX`;
`board.toml` `[kernel]` records the flags of the first publication.

The storage drivers (`drivers/storage/`) are linked through the source storage archive that
`tools/host/build-source-storage.sh` makes, with the RamBlock copy of `drivers/storage/ramblock/` (UniXNU RamBlock
737f6da + `iceland-ice3.patch`).

## 3. Generated driver bindings

The native drivers that replace or extend classes of Apple's kernel collection (`iokit/Native/GopFramebuffer`,
`IcelandHid`, `IcelandUsbHost`, `IcelandWatchdog`, `NullEthernet`, `SoftwareAES`) need two generated assembly files each,
`native_*_addresses_26C5035r.s` and `native_*_stubs_26C5035r.s`. They hold symbol addresses of Apple's macOS 27.3
(26C5035r) kernel collection and are therefore not published. Make them with the driver's own generator, from your
own kernel collection and the UniXNU ABI fixture it names (each generator checks the kernel collection's SHA-256
first):

```sh
python3 drivers/xnu/iokit/Native/GopFramebuffer/gen_abi.py bindings FIXTURE.json NativeLegacyDisplay.cpo \
    native_gop_stubs_26C5035r.s native_gop_addresses_26C5035r.s KERNELCACHE "provenance"
```

## 4. Kernel collection, loader and images

- XnuPrelink places the built kernel into Apple's 26C5035r kernel collection (`board.toml` `[prelink]`;
  `tools/host/prelink-promote.sh`).
- The EFI loader is HakiOS's `xnuloader` with `patches/hakios/0001-xnuloader-iceland-macos.patch`: it builds the
  device tree (ADT) for the Mac identity and the board (`configs/install-7.16r5e-adt-variant.toml`).
- `tools/iceland/mk-xnu-image.sh`, `mk-userdata.py` and the install kit (`scripts/install/`) make the boot image, the
  payload and the Data store.
- The GPU user space (Turnip, the Metal plugin, the shader cache app) is built by the public CI repository
  [iceland-gpu-userland](https://github.com/mzakamin-hub/iceland-gpu-userland), see `ci/`; the install kit pins the
  add-on by SHA-256 (`configs/gpu-addon.pins`).

## 5. Inputs from your own device and IPSW

`proprietary-files.txt` lists them: the macOS 27.3 (26C5035r) IPSW (kernel collection, OS volumes, trust caches),
the identity header made from it, and the tablet's firmware (GPU, audio DSP, Wi-Fi / Bluetooth, touch, camera) read
from the device. None of them goes into a repository.

## 6. Your tablet's storage identifiers

The UFS write path and the install tools only write inside the `userdata` partition, and they check its unique GPT
GUID (and LUN 0's disk GUID) first. Those GUIDs are unique to each tablet, so this repository carries an all-zero
GUID in their place (`drivers/xnu/bsd/dev/hakios_iceland_ufs.c` `userdata_guid`, `tools/iceland/mk-userdata.py`,
`w1-write.py`, `s8p-read.sh`, `s8p-outside.sh`, `w1-test.sh`): every such check refuses until you put in your own
tablet's values (`lsblk -o NAME,PARTUUID` on the tablet's Linux; `sgdisk -p` for the disk GUID).

## 7. Boot line

`configs/install-7.16r5e-kernel-args.toml` is the newest install line (64 words, 938 bytes). The loader limit is `len(kernel_args joined) + 18 <= 970`
bytes on this port (the owner's rule; xnu's own limit is 1024). Most defaults are built into the kernel
(`pexpert/arm/pe_builtin_args.c`), so the line stays short.
