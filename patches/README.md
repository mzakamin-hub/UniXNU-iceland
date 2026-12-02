# Patches

## Base

Apple's xnu-12377.121.6 (apple-oss-distributions/xnu, tag `xnu-12377.121.6`) with the hakios-arm64e-dada kernel patch
`kernel/xnu-12377.121.6-dada.patch` at commit 85896d8 (superboyyy/hakios-arm64e-dada, APSL-2.0; SHA-256
4df8910295925933ff066f31608e78908ed7629a9d45610aa01584bdc8966277). `scripts/apply-xnu.sh` makes this base, copies
`drivers/xnu/` in and applies the series below.

## `xnu-12377/`: the install-7.2 kernel (tested on hardware)

Source commit 83ad67cd (`kit2-dpa3`, 2 Dec 2026): every change to a file of the base, one patch per area, including
the base files the kernel removes (the Xiaomi 15 drivers of the dada layer and the phone's redwood audio, haptic and
guard drivers, SIZE1). Each file belongs to exactly one patch, so the patches are independent. New files are in
`drivers/xnu/`, not here.

This kernel is install 7.1's (`kit2-g3` e49591f0, written to the tablet on 2 Dec 2026) plus DisplayPort audio
(DPA1-DPA3). It contains every lane of the first publication's next-kernel series (SIZE1, STAB3, AUD2, PWR, SGN, ELD1),
the merged kernel `kit2-all` (interrupt conversions, Wi-Fi teardown fix, WS1, VSync lock, P2, DSP2, DisplayPort out
DP2-DP11) and the KIT3 gains. The tablet runs behind each part are in `docs/test-results.md`; the words that are off by
default (and why) are in `docs/changelog.md`.

The first publication's series (`xnu-12377/` = the install-6.9 kernel 642f4b87, and `xnu-12377-next/` = the lanes on
kit2-int3 d54d5da9) are in this repository's history at commit 0d9d074.

## `hakios/`: loader and build environment

Our changes to HakiOS as carried by hakios-arm64e-dada 85896d8 (`base/`): the EFI loader (`xnuloader`: Mac identity,
ADT for the board, NVRAM bank with a system partition, SysCfg header, boot-line length check), the macOS kernel build
(`xnu-build.sh`, the toolchain shims) and the ARM64E notes. Unchanged since the first publication: no hakios change
since then touches these files (the one new branch, `kit2-irqa`, changes the kaanapali QcomIris video tools, which
are GPL-2.0-only and not published; see `docs/excluded.md`).
