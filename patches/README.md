# Patches

## Base

Apple's xnu-12377.121.6 (apple-oss-distributions/xnu, tag `xnu-12377.121.6`) with the hakios-arm64e-dada kernel patch
`kernel/xnu-12377.121.6-dada.patch` at commit 85896d8 (superboyyy/hakios-arm64e-dada, APSL-2.0; SHA-256
4df8910295925933ff066f31608e78908ed7629a9d45610aa01584bdc8966277). `scripts/apply-xnu.sh` makes this base, copies
`drivers/xnu/` in and applies the series below.

## `xnu-12377/`: the install-7.6k kernel (tested on hardware)

Source commit f0c52b1b (`kern-4`, 8 Dec 2026): every change to a file of the base, one patch per area, including
the base files the kernel removes (the Xiaomi 15 drivers of the dada layer, SIZE1; and since K4 every POCO X5 Pro
(redwood) driver, the files the macOS kernel never compiles and the BCM2837 machine config). Each file belongs to
exactly one patch, so the patches are independent. New files are in `drivers/xnu/`, not here. Base + `drivers/xnu/`
+ this series is checked identical to the source tree (less the excluded generated bindings).

This kernel is install 7.2 / 7.3's (`kit2-dpa3` 83ad67cd) plus 99 commits, in the order they were installed: the App
cryptex mount and `dyld-align16k` (install 7.4), the K3-K5 gains and cleanup, the Safari union fixes and the Wi-Fi
race / PHY / loop fixes (install 7.5), the NativeMetal route and fast paths, the quiet build, the Bluetooth LE mouse,
the Wi-Fi rx watchdog and run-end fixes, WriteBooster and the storage transfer shape (kern-3, built as install 7.6),
and TRIM built in (kern-4, install 7.6k). The tablet runs behind each part are in `docs/test-results.md`; the words
that are off by default (and why) are in `docs/changelog.md`.

Earlier series are in this repository's history: the install-7.2 / 7.3 kernel (83ad67cd) at commit 7b1c951; the
first publication's (`xnu-12377/` = the install-6.9 kernel 642f4b87, and `xnu-12377-next/` = the lanes on kit2-int3
d54d5da9) at commit 0d9d074.

## `hakios/`: loader and build environment

Our changes to HakiOS as carried by hakios-arm64e-dada 85896d8 (`base/`): the EFI loader (`xnuloader`: Mac identity,
ADT for the board, NVRAM bank with a system partition, SysCfg header, boot-line length check), the macOS kernel build
(`xnu-build.sh`, the toolchain shims) and the ARM64E notes. Unchanged since the first publication: no hakios change
since then touches these files (`kit2-irqa` changes the kaanapali QcomIris video tools, which are GPL-2.0-only and not
published, see `docs/excluded.md`; `app1` and `stor-1` change the storage sources and tools, published in
`drivers/storage/` and `tools/`).
