# Patches

## Base

Apple's xnu-12377.121.6 (apple-oss-distributions/xnu, tag `xnu-12377.121.6`) with the hakios-arm64e-dada kernel patch
`kernel/xnu-12377.121.6-dada.patch` at commit 85896d8 (superboyyy/hakios-arm64e-dada, APSL-2.0; SHA-256
4df8910295925933ff066f31608e78908ed7629a9d45610aa01584bdc8966277). `scripts/apply-xnu.sh` makes this base, copies
`drivers/xnu/` in and applies the series below.

## `xnu-12377/`: the install-7.16r5e kernel (tested on hardware)

Source commit 0bb87668 (`inst17r5e`, 16 Dec 2026): every change to a file of the base, one patch per area, including
the base files the kernel removes (the Xiaomi 15 drivers of the dada layer, SIZE1; and since K4 every POCO X5 Pro
(redwood) driver, the files the macOS kernel never compiles and the BCM2837 machine config). Each file belongs to
exactly one patch, so the patches are independent. New files are in `drivers/xnu/`, not here. Base + `drivers/xnu/`
+ this series is checked identical to the source tree (less the excluded generated bindings).

This kernel is **`wave733-26C91` (`b5bba991`, `install-7.33r2-sipoff`)**: Wave 7.27 (**macOS 27.3.1 / `26C91`**) on top of
`install-7.26-sipoff` (`b4997773`, kept in history at `3eb90822`): 632/632 `26C91` Native ABI bindings + upstream
`darwin26-launch-constraint-kpi` for `26C91` AMFI + `ss-w727` `iceos_slot=2` zero-GPT-touch A/B slot-B root windows.

Earlier `p123-w726-all` (`b4997773`, `install-7.26-sipoff`): Wave 7.26 on top of `install-7.25-sipoff`
(`d6a0cbe6`, kept in history at `ae173117`): Darwin `26.3.0` release string (fixes Chrome/Claude `SIGTRAP`), opt-in
`awdl0` virtual P2P interface (`icewifi_awdl=1`, `IcelandWifiAwdl.cpp` + IOUC shared-memory event pipe + BT ch6 coex +
deferred `NativeNullAwdl` spawn after `en0`), and `kern_exec.c` daemon auto-allow for `wifip2pd`/`amsengagementd`/`contextstored`.

Earlier `p123-725-wave` (`d6a0cbe6`, `install-7.25-sipoff`): Wave 7.25 on top of `install-7.24-sipoff`
(`38a11e2f`, kept in history at `ccf43d8f`): 9 proven 7.24 defaults promoted into `PE_builtin_boot_args` (`819 B`
boot line), opt-in magnetic Pogo keyboard & trackpad (`pogo-kbd=4`, `takasugl` via `UniXNU/UniXNU-iceland` PR `#2`), paired with
`qcomiris-w725.o` (`OPPO-Pad-Mini` `#147`+`#148`) and `ath12k-w725.o` (`Ath12kWifi` `#27`). RAM-boot verified in
`w725a` and `w725c`, and flashed to `macos-boot` on 25 Dec 2026. Previously, install 7.6k's (`kern-4` f0c52b1b) plus 272 commits, installed as 7.7 to 7.16r5e: DisplayPort out,
Wi-Fi 6 / 7 and receive batching, GPU recovery and fence-deadline boost, the CPU and display timing work, the camera PLL
reset, the touch trackpad and pen, UFS reset and queued tags, the SysCfg service and the quieter launch-daemon lists.
(Install 7.6k's kernel is at commit 7988e677 of this repository; install 7.2 / 7.3's is at 7b1c951.) The tablet runs
behind each part are in `docs/test-results.md`; the words that are off by default (and why) are in `docs/changelog.md`.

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
