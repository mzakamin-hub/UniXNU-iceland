# Decisions

The project's standing decisions, as they affect the code here.

| Decision | Effect |
| --- | --- |
| macOS 27.3 (26C5035r) first; the iPadOS port is a separate, parked project | only macOS work is in this repository; iPadOS-specific code is gated or absent |
| Our own EFI loader builds the ADT (deviation D1 from UniXNU's DarwinBoot + device tree generator) | `patches/hakios/0001-xnuloader-iceland-macos.patch`; `board.toml` `[adt.*]` records the values |
| sheng is the hardware reference | each hardware change cites sheng's way first |
| Code from other projects is ported only under a licence that allows it, with attribution; GPL sources give facts only | see `NOTICE.md` |
| No relaxation of AMFI or code signing beyond what the boot needs | code-signing defaults stay; Apple-ID and FairPlay helpers are boot-argument gated and off by default |
| Boot line at most 970 bytes (len + 18), defaults built into the kernel | `pexpert/arm/pe_builtin_args.c`, `configs/install-6.9-kernel-args.toml` |
| Keep macOS's 9 V USB-PD request | the battery driver asks for 9 V like stock |
| No full `sysctl -a` on the tablet (it crashed macOS twice before a fix) | named sysctls only; `kern.apfs_stats` fixed |
| Storage writes only with the owner's approval; Linux's partitions stay read-only during macOS runs | the install scripts check, write one range and read it back |
| Install 6.9 (30 Nov 2026): USB host word `iceusbh=469237687`, the GPU words that passed, the SysCfg header, Photo Booth fix held back | `configs/install-6.9-kernel-args.toml` |
| Kernel room: dead code removed and large linked data moved to `__BOOTDATA` (SIZE1), boot line limit raised toward 1023 | `patches/xnu-12377-next/` (untested on hardware) |
