# Decisions

The project's standing decisions, as they affect the code here.

| Decision | Effect |
| --- | --- |
| macOS 27.3 (26C5035r) first; the iPadOS port is a separate, parked project | only macOS work is in this repository; iPadOS-specific code is gated or absent |
| Our own EFI loader builds the ADT (deviation D1 from UniXNU's DarwinBoot + device tree generator) | `patches/hakios/0001-xnuloader-iceland-macos.patch`; `board.toml` `[adt.*]` records the values |
| sheng is the hardware reference | each hardware change cites sheng's way first |
| Code from other projects is ported only under a licence that allows it, with attribution; GPL sources give facts only | see `NOTICE.md` |
| No relaxation of AMFI or code signing beyond what the boot needs | code-signing defaults stay; Apple-ID and FairPlay helpers are boot-argument gated and off by default |
| Boot line at most 970 bytes (len + 18), defaults built into the kernel; proven words go into built-in argument sets and one-word masks (`iceset=10`, `icekit3=`) | `pexpert/arm/pe_builtin_args.c`, `configs/install-7.6k-kernel-args.toml` (952 B) |
| Keep macOS's 9 V USB-PD request | the battery driver asks for 9 V like stock |
| No full `sysctl -a` on the tablet (it crashed macOS twice before a fix) | named sysctls only; `kern.apfs_stats` fixed |
| Storage writes only with the owner's approval; Linux's partitions stay read-only during macOS runs | the install scripts check, write one range and read it back |
| Install 6.9 (30 Nov 2026): USB host word `iceusbh=469237687`, the GPU words that passed, the SysCfg header, Photo Booth fix held back | the first publication (commit 0d9d074) |
| Kernel room: dead code removed and large linked data moved to `__BOOTDATA` (SIZE1), boot line limit raised toward 1023 | in `patches/xnu-12377/` since install 6.10 |
| Convert polling loops to interrupts the sheng / piano way, one shared helper, each conversion behind its own word and proven on the tablet before it is built in | `osfmk/arm64/iceirq*`, argument set 2 |
| Never stop the audio DSP at run time and never release its hardware resources on the DisplayPort path; hold the TDM clock instead of programming the LLCC island (the hypervisor blocks it) | `icedsp_holdclk`; no LLCC write at all since K4 (`icellcc_island` removed) |
| DisplayPort out first, then DP audio; train the faster link (HBR2 first when the sink allows) | `icedp_rate_try=hbr2` on the line |
| Words with a power cost and no owner-visible gain stay off (the CPU floors of WS1); the GPU UI floor goes to 1000 MHz, not 1200 (owner, 2 Dec) | `docs/changelog.md` "In the kernel but off by default" |
| Install 7.2 (2 Dec 2026): install 7.1's line plus DisplayPort audio (`icedpa=79`) | in history; later lines carry it |
| Install 7.3 (2 Dec 2026): 7.2 + the G-1 add-on + `icegpu_uifloor=1000`, written without its own tablet run (owner's call) | in history (commit 7b1c951) |
| Test autonomously and be the judge (owner, 5 Dec): every RAM-boot test runs and is judged without asking; storage writes, pushes and deletions still need the owner's yes | `scripts/auto/`; the install kits' owner words |
| NativeMetal is the primary GPU route (owner, 4 Dec): WindowServer and every process on NativeMetal by default, AdrenoMetal only behind `agx-nmone=0` | kern-2 default; GPU add-on `addon-kit2-fast-1` |
| Installed systems are silent (owner, 5 Dec): SSH is the only live service, diagnostics and logs only in RAM boots | `icequiet` built in, `icekmsg=0` on the line |
| New code covers our hardware only: no other-device code, no words that are never used, built-in `=1` with an off word (owner, 5 Dec) | K4 / K5 cleanup; the off words in `docs/changelog.md` |
| Fixes and tests follow other ports' methods; the values come from our own A840 / SM8850 (owner, 7 Dec) | e.g. 0044 (Mesa's preamble method), TRIM (yzddmr6's method), the transfer limit (caihong's method) |
| Install 7.6k (8 Dec 2026): kern-4 (kern-3 + TRIM built in) + the fast-1 add-on + the import cache walks off on the line, written without a RAM proof of the exact combination (owner's call), 7.5 kept as the rollback | `configs/install-7.16r5e-kernel-args.toml`, `configs/gpu-addon.pins` |
| Install 7.16r5e (16 Dec 2026): inst17r5e, the add-on allk-25r5 and the 938-byte line, written with the owner's yes; the system volume protection relaxed only by `icecsr_fs=1` on the line (owner gate); the idle vblank tick, deeper sleep, the pen and the GPU wake fix off by default after the 16 Dec RAM results; 7.15 kept as the rollback | `configs/install-7.16r5e-kernel-args.toml`, `configs/gpu-addon.pins`, `scripts/install/7.16r5e/` |
