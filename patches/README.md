# Patches

## Base

Apple's xnu-12377.121.6 (apple-oss-distributions/xnu, tag `xnu-12377.121.6`) with the hakios-arm64e-dada kernel patch
`kernel/xnu-12377.121.6-dada.patch` at commit 85896d8 (superboyyy/hakios-arm64e-dada, APSL-2.0; SHA-256
4df8910295925933ff066f31608e78908ed7629a9d45610aa01584bdc8966277). `scripts/apply-xnu.sh` makes this base, copies
`drivers/xnu/` in and applies the series below.

## `xnu-12377/`: the install-6.9 kernel (tested on hardware)

The kernel installed on the test tablet on 30 Nov 2026 (source commit 642f4b87): every change to a file of the base,
one patch per area. Each file belongs to exactly one patch, so the patches are independent. New files are in
`drivers/xnu/`, not here.

## `xnu-12377-next/`: next-kernel lanes (UNTESTED ON HARDWARE)

The lanes built after install 6.9 and integrated on kit2-int3 (d54d5da9), one patch per integration step, in order:
SIZE1 (linked firmware and big buffers moved to `__BOOTDATA`, dead dada / redwood drivers removed, built-in argument
sets, boot line toward 1023 bytes), STAB3 (GPU TSB status read), AUD2 (per-stream audio ownership and volume control),
PWR (PCIe power steps), SGN (Apple ID helpers, off by default), ELD1 (CPU / GPU logging trimmed). They passed host and
QEMU checks only.

## `hakios/`: loader and build environment

Our changes to HakiOS as carried by hakios-arm64e-dada 85896d8 (`base/`): the EFI loader (`xnuloader`: Mac identity,
ADT for the board, NVRAM bank with a system partition, SysCfg header, boot-line length check), the macOS kernel build
(`xnu-build.sh`, the toolchain shims) and the ARM64E notes.
