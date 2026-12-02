# Decisions

The project's standing decisions, as they affect the code here.

| Decision | Effect |
| --- | --- |
| macOS 27.3 (26C5035r) first; the iPadOS port is a separate, parked project | only macOS work is in this repository; iPadOS-specific code is gated or absent |
| Our own EFI loader builds the ADT (deviation D1 from UniXNU's DarwinBoot + device tree generator) | `patches/hakios/0001-xnuloader-iceland-macos.patch`; `board.toml` `[adt.*]` records the values |
| sheng is the hardware reference | each hardware change cites sheng's way first |
| Code from other projects is ported only under a licence that allows it, with attribution; GPL sources give facts only | see `NOTICE.md` |
| No relaxation of AMFI or code signing beyond what the boot needs | code-signing defaults stay; Apple-ID and FairPlay helpers are boot-argument gated and off by default |
| Boot line at most 970 bytes (len + 18), defaults built into the kernel; proven words go into built-in argument sets and one-word masks (`iceset=10`, `icekit3=`) | `pexpert/arm/pe_builtin_args.c`, `configs/install-7.2-kernel-args.toml` (850 B) |
| Keep macOS's 9 V USB-PD request | the battery driver asks for 9 V like stock |
| No full `sysctl -a` on the tablet (it crashed macOS twice before a fix) | named sysctls only; `kern.apfs_stats` fixed |
| Storage writes only with the owner's approval; Linux's partitions stay read-only during macOS runs | the install scripts check, write one range and read it back |
| Install 6.9 (30 Nov 2026): USB host word `iceusbh=469237687`, the GPU words that passed, the SysCfg header, Photo Booth fix held back | the first publication (commit 0d9d074) |
| Kernel room: dead code removed and large linked data moved to `__BOOTDATA` (SIZE1), boot line limit raised toward 1023 | in `patches/xnu-12377/` since install 6.10 |
| Convert polling loops to interrupts the sheng / piano way, one shared helper, each conversion behind its own word and proven on the tablet before it is built in | `osfmk/arm64/iceirq*`, argument set 2 |
| Never stop the audio DSP at run time and never release its hardware resources on the DisplayPort path; hold the TDM clock instead of programming the LLCC island (the hypervisor blocks it) | `icedsp_holdclk`; `icellcc_island` off |
| DisplayPort out first, then DP audio; train the faster link (HBR2 first when the sink allows) | `icedp_rate_try=hbr2` on the line |
| Words with a power cost and no owner-visible gain stay off (the UI floors of WS1) | `docs/changelog.md` "In the kernel but off by default" |
| Install 7.2 (2 Dec 2026): install 7.1's line plus DisplayPort audio (`icedpa=79`) | `configs/install-7.2-kernel-args.toml` |
