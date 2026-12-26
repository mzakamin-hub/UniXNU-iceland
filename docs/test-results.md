## 25 December 2026 (`install-7.27-sipoff` `38f67783` — macOS 27.3.1 / `26C91`, 20/20 PASS & Flashed)

| Run | Kernel | Verdict | Key Results |
| --- | --- | --- | --- |
| `w727c` | `wave727-26C91` (`38f67783`, `6238151b`, `iceos_slot=2`) | **PASS (20/20)** | `PRODUCT_VERSION=27.3.1`, `BUILD_VERSION=26C91`, `OSRELEASE=26.3.0`; all 3 Slot-B `26C91` VerifiedRoot volumes mounted (`OS` 14.39 GB, `SystemOS` 2.92 GB, `App` 52.4 MB) over persistent `Data`; 0 panics/SMMU/PAC/IRQ faults, 0 `.ips` crash reports; `en0` (`lqm 100`, 10/10 pings 0% loss, 3.0 ms avg) + `awdl0` UP + `wifip2pd` live; `26C91 bluetoothd` + `QcaBTType0.dylib` + `BlueTool` `/dev/cu.BLTH` probe clean; `NMAdrenoMetal` / `Metal 2` `3392x2400 @ 120 Hz` (`20/20` swaps accepted, 0 GPU faults); `CHROME_HEADLESS_PASS=1`. |

## 25 December 2026 (`install-7.26-sipoff` `b4997773` — 100% PASS & Flashed)

| Run | Kernel | Verdict | Key Results |
| --- | --- | --- | --- |
| `w726a` | `p123-w726-all` (`c2f794c0`, `icewifi_awdl=0`) | **PASS** | 0 panics/SMMU/PAC/IRQ faults across 30,495 kernel lines; `OSRELEASE=26.3.0`; `Google Chrome 159.0.8154.113` (`CHROME_HEADLESS_PASS=1`) & `Claude 19.56994.1` (`CLAUDE_NO_SIGTRAP=1`); `DASD_4099_LAST2M=0` (`ctxoff=0`); `amsaccountsd` 0% CPU; `PreventSystemSleep=0`; `638/638` swaps; `icewifi_lqm: 100`; `AGX-GL-PROBE: PASS (fails=0)`. |
| `w726f` | `p123-w726-all` (`b4997773`, `icewifi_awdl=1`) | **PASS** | 0 panics/SMMU/PAC/IRQ faults across 12,632 kernel lines; `en0` (`DHCP IPv4`, `lqm 100`, 0% ping loss) + `awdl0` (`UP`, `fe80:: link-local`, `IFEF_AWDL`) live simultaneously; `wifi-awdl: started awdl0`; `wifip2pd` bound (`ctrl-set 120/164`, `chanseq 129`, `0.0%` CPU); `CHROME_HEADLESS_PASS=1`; `539/539` swaps; load avg `1.98`. |

# Test results

Every test boots the tablet from RAM or from its storage, runs unattended (or with the owner present where a person
has to look or touch), and is judged from the kernel log, the macOS unified log and the USB console. The automation
is in `scripts/auto/` and `scripts/q7/`. A case passes only if macOS comes up, the kernel log is complete, there is
no panic, no SMMU fault and no unexpected exit, and the case's own rules (`scripts/auto/rules/<case>.rules`) hold.
"Known artifacts" below are rule rows that fail for reasons outside the kernel (a word the line no longer carries,
a log line split by another print, the short schedule).

## 25 December 2026 (`install-7.25-sipoff` `d6a0cbe6` — Verified & Flashed)

| Run | Kernel | Verdict | Key Results |
| --- | --- | --- | --- |
| `w725a` | `p123-725-wave` (`17d128d0`) | **PASS (functional)** | 0 panics/crashes/faults; `qcomiris-w725.o` + `ath12k-w725.o` live (`link quality 100`, `267/267` swaps); all 9 newly-built-in `PE_builtin_boot_args` active (`icetouch_geni` 8 MHz 3/3 PASS, `icetouch_coal=8`, `icedpu_ubwc: en=1`, `icesns=1` 4,100 accel + 1,664 lux, `AGX-GL-PROBE: PASS (fails=0)`); read-only `icesvooc=1` safety guards skipped owned buses cleanly. |
| `w725c` | `p123-725-wave` (`d6a0cbe6`) | **PASS (functional)** | 0 panics/crashes/faults; `INSTALLCAND-725` (`78` files, `0` failed, `protected 43 (0)`); `NMAdrenoMetal` `0214` live across WindowServer/Finder/Siri AI/VTDecoderXPCService (`320/320` swaps); both factory OnePlus Pad 4 XN251 ICC profiles installed in `/Library/ColorSync/Profiles/Displays/`; `AGX-GL-PROBE: PASS (fails=0)`; `icetouch_geni` 8 MHz 4/4 PASS; opt-in `pogo-kbd=4` linked with 0 `__DATA` growth. |

Currently on tablet storage: **`install-7.25-sipoff`** (`d6a0cbe6` + `INSTALLCAND-725`, flashed 25 Dec 2026 via `s4-slot-i796`, `ro-baseline` PASS).

## 25 December 2026 (`install-7.24-sipoff` `38a11e2f` — 100% PASS & Flashed)

| Run | Kernel | Verdict | Key Results |
| --- | --- | --- | --- |
| `w724a` | `p123-724-all` (`7058b30f`) | **PASS** | 0 panics/crashes/faults; `icetouch_geni=1` 8 MHz (`218 ms`, 28x speedup, touch ready); `icesns=1` all 6 sensors found (3,320 accel + 1,347 lux samples); `/options` live `IODTNVRAM`; `sched-daemon-ecore=1`; `LSKDD_COUNT=0`; `INSTALLCAND-723` live (`256/256` swaps). |
| `w724b` | `p123-724-all` (`38a11e2f`) | **PASS** | 0 panics/crashes/faults; **`AGX-GL-PROBE: PASS (fails=0)`** (`SetIDMode(7)`, `SetShape(9)`, `CopyBufferPort(0x14)`, `ReadLock(12) out_sz=88`, `Broker Attach/Query/Present/Unreg`); `icetouch_geni=1` 8 MHz 2/2 PASS; `icetouch_coal=12`; `platform-sleep=1` installed cleanly; `icesns=1` (3,825 accel + 1,553 lux); `/options` `IODTNVRAM`. |

Currently on tablet storage: **`install-7.24-sipoff`** (`38a11e2f` + `INSTALLCAND-724`, flashed 25 Dec 2026 via `s4-slot-i795`, `ro-baseline` PASS).

## 24 - 25 December 2026 (`install-7.22-sipoff` `dc465e7e` & `install-7.23-sipoff` `f816b83e` — Flashed)

| Run | Kernel | Verdict | Key Results |
| --- | --- | --- | --- |
| `op2f` | `p123-op2pro-1` (`dc465e7e`) | **PASS** | 20-min RAM boot; 100% display swaps accepted (`283/283`, `231/231`, `206/206`, `131/131`), 0 `verify_swap failed`, `akd` Anisette succeeded, `AppleIDSettings` HTTP 200 (past 403 Unsupported Device). |
| `trka` | `p123-723-abc` (`f816b83e`) | **PASS** | Track A verified: 0 panics/faults, `229/229` swaps accepted, `SoftwareAES` KAT 1 (`fairplay_0x899_uses=2`), ADT `insecure_hpr=1` & `fp-identity-scrambler-version=2` (`fpdi_42651_count=0`), `en0` MAC match, Wi-Fi LQM `100`, `icevrr=60` `under=0 fails=0`. |
| `trkb`, `trkb5`, `trkabc` | `p123-723-abc` (`f816b83e`) | **PASS (kernel + Track C)** | 0 panics, 0 new crashes, 0 SMMU/PAC/IRQ-storm faults; B1 `icedpu_ubwc=1` (`static=0x103e`, 0 errors); B3 FastRPC ring `0-1 ms` attach (`22b ATTACH PASS`, `330/330` reqs); B4 `icebatt_slppoll=30000`; B5 live `IOSurface` KPI proof (`open(0x20)`, `GetState(2)`, `SupportsIOSurface=1`, `GetBufferCount=2`, `open(0x0)`, `Attach(23)` `64x64` Mach ports, `Query(20)`, `Present(24)`, `Unreg(22)`); Track C `NMAdrenoMetal` PR #122 (`0213`) live (`254/254` swaps) + `baldur-osk` live under AMFI. B2 `icetouch_geni=1` passed 2/3 boots (`148 ms`, 41x speedup) and failed `reset state 0` on `trkabc` -> kept OFF by default on `install-7.23-sipoff`. |

Currently on tablet storage: **`install-7.23-sipoff`** (`f816b83e` + `INSTALLCAND-723`, flashed 25 Dec 2026 via `s4-slot-i794`, `ro-baseline` PASS).

## 24 December 2026 (`kernel-c6-721` `97e42576` — RAM-boot `GO`)

| Run | Kernel | Verdict | Key Results |
| --- | --- | --- | --- |
| `c6perf`, `c721a`, `c721b` | `kernel-c6-721` (`97e42576`) | **GO** | 0 panics / faults / alarms / underruns; picture `17.85 s`; Finder `19.80 s`; `hw.memsize=11433934848` (`+425.4 MiB` via `iceram_more=1`); `3604 MB` 4K free RAM at 480 s; `icevrr=60` (0 underruns, 0 FIFO errors); `icevideo=1` (stage 6); `iceusbh_t8=1`; `icecpu_gearoff=4`; `icebatt_weak/halt/haltthr=1`; `icecsync_addr=1`; `icepanel_hz=144` and `icewifi_sae=2` safely fall back until display-clock/SAE driver hook (`SSV=p123sd2`, `LXV=w5g`). |

Currently on tablet storage: `install-7.20-sipoff` (`65d9e954`). The `install-7.21-sipoff` kit is built awaiting owner write approval.

## 8 - 16 December 2026 (install 7.7 to install 7.16r5e)

The install writes of this span are 7.7, 7.14, 7.15, 7.16r3c-sipoff and 7.16r5e (each written and read back, the
storage write protection re-armed). The per-run table of this span is not part of this update; the evidence the
project keeps for each feature is in the feature table below and in [porting.toml](porting.toml).

## 2 - 8 December 2026 (install 7.4 to install 7.6k)

All runs below are RAM boots of the tablet unless the row says otherwise. "First pass FAIL, PASS on review" means
the automatic judge failed rule rows that were wrong for the case (the rule, not the kernel), each named in the run's
record.

| Case | What it tested | Result |
| --- | --- | --- |
| install 7.4, 7.4d, 7.4e | the writes (owner approved, 2 Dec): the macOS boot slot, and for 7.4 the App cryptex volume (Safari) as a second range | written and read back; the write protection re-armed; the outside-the-slot baseline renewed after the App range |
| saf2a, saf2b | the union lookup fixes (`iceunion_lower`, `iceunion_rdeof`, `iceunion_bulk`) | saf2a incomplete (Wi-Fi rx died after a rejoin, no pull); saf2b PASS: **Safari launches**, Safari.framework lists 5 entries (was EINVAL), Safari + WebKit GPU / Networking / WebContent alive through 3 launches, no crash report |
| app2b, app3a, app3d, app3e | the APP2 / APP3 / K3 words (CPU poll, GPU boost after a missed flip, UI thread groups, lid switch, TSENS re-read, battery health) | PASS; the power cost of `icegpu_dwb` / `icecpu_fpoll` is one A/B sample (at most ~100 mA), a saving not proven |
| app4b | K4: the redwood drivers out, never-compiled files out, no LLCC write | PASS: the removed-line rules hold, the way-down order unchanged |
| app5a, app5b, app5c | K5: our machine config ICELAND, Mac sizing, MacOSX code-signing options, 77 dead words gone | PASS x3 |
| wifi1d | the Wi-Fi race, PHY and busy-loop fixes | PARTIAL: the loop fix proven (10 s step max ~15 k, was ~595 k), 7 radio off/on cycles rejoin; the race itself never reproduced |
| int3a | the 7.5 kernel (K5c + Safari + Wi-Fi) | PASS with caveats (three rule rows wrong for the case); became install 7.5 |
| install 7.5 | the write (owner approved, 5 Dec 19:41) | written and read back; the write protection re-armed |
| wsnm1 - wsnm6f | WindowServer on NativeMetal (route, constant trim, fallback) | wsnm1 FAIL (0 submissions; the AIR linkage error found in wsnm2), wsnm3 PARTIAL, **wsnm4 PASS: WindowServer runs on NativeMetal**, wsnm5 / wsnm6b PASS (every process routed), wsnm6f PASS (the fallback after two WindowServer exits) |
| btm1a | the BLE mouse (owner present) | PASS on review: pairs, the pointer moves and clicks (the rule assumed the mouse's first HID collection) |
| wifi1f, wifiend1 | the rx watchdog; the station leaves before the driver exits | wifi1f PASS on review (the pull's log readers fixed; three PHY / rate rows have no reader without root); wifiend1 PASS: 11 radio cycles, "stopped cleanly", no panic |
| int4a, int4q | the quiet build (`icequiet`) | PASS on review: families off, the USB console carries no log |
| ubpx1, fxpx1 | NativeMetal pixel checks (UBWC, system-memory clear) | ubpx1 FAIL (24576 wrong pixels = the system-memory pass cleared the whole attachment); fxpx1 PASS with the fix (0 wrong) |
| fps* (fpsl, fpsk, fpsm) | move1 frame rates, standard path vs NativeMetal variants | standard path 71.0 / 67.9 fps; WindowServer on NativeMetal with render targets in system memory (t2sys) ~69.9 fps |
| kinv1c, kinv0 | the import invalidate walks (`iceagx_impinval`) | PASS both; video A/B SAME: no visible gain |
| kgst1 | the NM-only default (kern-2: GetStatus, `agx-nmone`) | PASS: WindowServer and every listed process on NativeMetal, no fallback, no agx words on the line |
| wb1 | WriteBooster by default | PASS: supported 1, enabled 1, flush 1 |
| trim1 | TRIM of the Data store (owner approved) | PASS: 382 unmap calls, 9.24 M pages (36 GB) in 14.4 s, 0 failed, Data read / write 0 errors |
| rst1, rst2 | `icepcie_stopsafe` at the run's end | PASS: clean resets (kern-3: 5 of 5) |
| i76r, i76r0 | the 7.6 kernel with the import cache walks on / off | rules PASS (the trail reader rows unjudgeable); fps_draw 27.1 on, 35.6 off (+31 %) |
| imp1, imps1, imp0, i76g2 | NativeMetal 0044 (shader immediates through the preamble) | imp1 webcam CLEAN; imps1 9 of 9 scan-out shots CLEAN; imp0 (0044 off) brings the glitches back; i76g2 clean including 4 Mission Control cycles |
| m16a | `icevm16` (16 KiB placement) | FAIL: 108 WebContent mappings not on 16 KiB (Safari ran); under review |
| WCN7860 end of run | 203 runs counted | the firmware never answered WLAN mode OFF in 3; `icepcie_stopsafe` keeps PCIe0 powered under the driver |
| install 7.6k | the write (owner approved, 8 Dec) | written and read back (748715ce), the rest of the storage checked unchanged (two expected rows in the post-write comparison), the write protection re-armed |

## 30 November - 2 December 2026 (install 6.10 to install 7.3)

| Case | What it tested | Result |
| --- | --- | --- |
| sizet1 | SIZE1: firmware linked into `__BOOTDATA`, built-in arguments | PASS for SIZE1: touch firmware and GPU GMU / SQE / zap images load from `__BOOTDATA`, userland up, no panic, Wi-Fi up |
| final1 | kit2-final1 (6.9 + the next-kernel lanes + FINAL1) | PASS: 73 checks, no panic or SMMU fault; became install 6.10 |
| nxacall | the callout / timer probe | PASS: the poll loops that wake the CPU most, measured (DSP and Wi-Fi pumps ~800 a second each, video ~400) |
| dsp1b | audio DSP and battery doorbells by interrupt (IPCC) | PASS, GAIN: ~42-45 interrupts a second, 0 misses; DSP thread ~800-870 -> ~26-33 wakes a second, battery ~95 -> ~1.2 |
| irqa1 | route to CPU0, video interrupt and poll park, GPU governor park | PASS, GAIN: the ~400 a second video poll gone while the VPU is off; no regression on CPU0 |
| btt1 | Bluetooth UART and RX-wake interrupts, touch interrupt | PASS, GAIN: Bluetooth pump ~90 -> ~5 waits a second; touch attached (no taps in an unattended run) |
| wifi1 | Wi-Fi teardown fix, Wi-Fi by PCIe MSI | PASS, GAIN: the end-of-run kernel abort gone; Wi-Fi pump ~760-800 -> ~34 a second |
| usb1 | USB poll tiers and the DWC3 interrupt | PASS, GAIN: ~210 -> ~65 passes a second; the USB console complete |
| pmt1 | thermal threshold interrupts, button interrupts | PASS: all 7 TSENS controllers attached and proven; key presses need an attended run |
| ws1 | governor and GPU ramp on input, 120 Hz drags, UI floors | PASS, GAIN: ~95 / 99 fps while drawing (was ~89 / 95); the floors cost ~1-2 W (not adopted) |
| fps1a, nxb2q | frame-time probe; the VSync sequence lock | the late frames are late on WindowServer's side; the lock cuts flip-to-latch by ~1.4 ms, no fps change |
| sc3a, sc3bq | the shader-cache fix (GPU user space) | PASS: the cache settles at ~134 s, no rebuild worker on later boots |
| gpu4tex, gpu4texr | elden's texture fix (GPU user space) | PASS: stable, no "invalid transfer layout" |
| nm1, nm2 | refused-command-buffer signal; cross-process shared events | PASS (stability; nm2's events attach in WindowServer and others) |
| wfi0 | the Wi-Fi pump's adaptive wait | PASS, small gain; superseded by wifi1 |
| nxaboostb, nxaboost | sheng's temperature-gated CPU boost | PASS, no gain: not merged |
| nxar40b, nxar40 | idle memory-pressure release | PASS, no power gain: not merged |
| dsp1a, dsp2a | programming the LLCC island slice | FAIL-safe: the hypervisor aborts the AND view and the per-bank pages; refused, nothing written; deferred |
| dp3, dp5 | a fake second display | dp3 FAIL (Core Animation's 'b3a8' framebuffer killed WindowServer); dp5 PASS (colorimetry 0: BGRA, extended desktop) |
| dp4c, dp4s2 | DP alt-mode census and notification decode (owner present, dock) | PASS: pin D, HPD, orientation decoded on real hardware |
| dp6s2, dp6t | the SBU mux over SE-DMA I2C | PASS: the mux set both ways, read back, the I2C engine restored |
| dp7s2, dp8s2 | the AUX channel | dp7: the PHY reset found; dp8: AUX works, DPCD 1.4 read, EDID read in both orientations |
| dp9s2 | link training and the controller's test pattern (owner present, monitor) | PASS: trained at 1.62 Gbit/s x 2 lanes; the first picture on the external monitor |
| all1dp | the merged kernel kit2-all with DisplayPort out (owner present) | PASS: colour bars, then the macOS desktop on the monitor at 1920x1080 at 60 Hz, 2.7 Gbit/s x 2, at both plugs |
| all1dp2 | the same at HBR2 first | PASS: 5.4 Gbit/s x 2 lanes, no fallback, desktop at both plugs |
| allg1 | kit2-all, every gain on, unattended | PASS: no panic, no WindowServer crash, all ten set-2 gains attach, Wi-Fi stops cleanly; became install 7.0b |
| g3dsp | the TDM clock hold | PASS: the DSP stop acknowledged after 98 ms instead of going fatal |
| g3all | all six KIT3 gains | PASS for five; the coherence probe (G3) does not pass, so it stays off; became install 7.1 (`icekit3=59`) |
| dpa1s | DP audio caps and the audio engine (owner, dock, TV) | PASS: 2-channel LPCM 48 kHz offered, the engine on and off cleanly, the link unaffected |
| dpa2s | a kernel tone through the ADSP's DisplayPort path (owner, dock, TV) | PASS (the full DP audio proof): 10 beeps from the TV at the first plug and after the flipped re-plug; the ADSP graphs closed before the engine went off at each unplug |
| dpa3s | macOS's "DisplayPort" output device (owner, dock, TV) | PARTIAL. In the log: the device published (transport DisplayPort, default output); two macOS playbacks on the first plug (3.3 s, 3.9 s; 47-48 k frames a second, 0 late, 0 lost); the volume slider drives it (-16 to -39.75 dB); clean unpublish at HPD low before the engine off; no ADSP stop or PRM release; 0 panics. Not in the log: continuous play >= 10 s, mute, unplug while playing, playback on the second plug, the switch to the speakers; the DisplayPort and speaker volumes moved together (to check); the automatic `say -a` test crashed inside `say` |
| install 6.10, 7.0b, 7.1 | the writes to the tablet's macOS boot slot (owner approved) | written and read back; the storage write protection re-armed each time |
| install 7.2 | the write (owner approved, 2 Dec 09:29) | written and read back (macOS boot slot), the rest of the storage unchanged, the write protection re-armed; the older images were then deleted; kept as 7.3's rollback |
| b72 | install 7.2's line as the baseline for the 7.3 changes (unattended) | ABORTED: the owner restarted the tablet during the run; no result |
| gfl1, g1u | the GPU UI floor at 1000 MHz alone; the G-1 add-on alone | NOT RUN (removed from the queue by the owner: install directly) |
| install 7.3 | the write (owner approved, 2 Dec ~10:26) | written and read back (a294439a), the rest of the storage unchanged, the write protection re-armed; no tablet test of either change before the write |

## 29-30 November 2026 (the runs that led to install 6.9)

| Case | What it tested | Result |
| --- | --- | --- |
| uh11, uh11d | USB host through the Type-C port (owner present) | PASS: a USB 3 stick at 5 Gbps on the desktop, a keyboard at 12 Mbps; the port-power floor alone is enough |
| cam3t | camera stream timing | PASS: 176 / 176 frames, 150 / 150 probe pictures, no frame gaps |
| cam3o | camera apps (owner present) | PARTIAL: QuickTime Player live preview and recording work; Photo Booth captures but its viewfinder stayed blank |
| pbva | Photo Booth viewfinder fix (`agx-cishaderwrite=1`) | PARTIAL: every Core Image error gone (652 to 0), no visual proof yet; held out of install 6.9 |
| stabr | PMIC power-on log, forced PCIe settings, GPU ECO bits | PARTIAL: all pass except the audio DSP stop-first word (no acknowledgement), which stays off |
| stabhr | GPU restart variant 2 (owner present) | FAIL: the GPU stayed in secure mode after the restart; stays off |
| rst1o | default GPU restart (owner present) | PASS: three restarts in ~21 ms, hang test passes, no SoC reset |
| chkor | empty SysCfg header in the device tree (owner present) | PASS: apps open quickly; in install 6.9 |
| gpa1s, gpams, gpb1s, gpbms, gpb5 | GPU add-on variants | PASS |
| chgas / chgbs / chgb1s / chgaf / chgb1f | command-buffer waits and WindowServer budget | `agx-cbwait=1` alone: gesture fps 12.1 / 9.3 to 26.5 / 26.8, WindowServer CPU down; `agx-wsbudget` FAIL (CPU x2) |
| gpu3s | the GPU word set | FAIL (WindowServer idle spin, +718 MB wired); install 6.9 went back to the previous add-on words |
| all1off, all1on2, all1nu | install-6.9 kernel in QEMU with and without its built-in sets | PASS after one set word was found to loop WindowServer and was dropped |
| i690q, rehearsal B | install-6.9 kit in QEMU and the install rehearsal | PASS |
| install 6.9 | the write to the tablet's macOS boot slot (owner approved) | written and read back; the storage write protection was re-armed |

## Feature status

The table below is the feature matrix the project keeps (status, an estimate of completeness, and the evidence).

| Area | Feature | Status | Estimate | Evidence |
| --- | --- | --- | --- | --- |
| Boot & kernel | RAM boot chain (U-Boot, UniXNU, DarwinBoot, XNU) | Working | 95 % | 40+ tablet boots 17-23 Nov, Fedora back each time, 0 panics except the QcomIris smoke (0z132, 0z169, 0z188); twice the tablet hung in ABL fastboot before our code and needed a power-key hold (0z93, 0z101) |
| Boot & kernel | Install on tablet storage (dual boot with Fedora) | Working | 95 % | install 7.16r5e written 16 Dec 2026 (owner approved): one range at the macOS boot slot (macos-boot image 7b4110b4), read back equal; the rest of the storage checked unchanged; storage write protection re-armed. Kernel inst17r5e 0bb87668, GPU add-on addon-kit2-allk-25r5 (gpu.addon c333e414, trust cache 3a9bfa85), line 585d06fb (938 B). It replaced 7.16r3c-sipoff (87f48046). Earlier writes: 7.4 to 7.6k (2 - 8 Dec), 7.7 (8 Dec), 7.14, 7.15 (15 Dec), 7.16r3c-sipoff (16 Dec); each written and read back, the write protection re-armed. Install 7.15 is kept as the rollback. |
| Boot & kernel | 8 CPU cores with governor and idle | Working | 95 % | 8 of 8 cores (Qualcomm Oryon; the CPU ID read on the tablet 5 Dec: SVE2, SME, PAC, BTI). icecpu_fpoll (the CPU load polled every 8 ms while drawing; raises to 3628 MHz) and icesched_uitg (WindowServer's thread groups UI-critical) are in the kernel since install 7.5 (app2b, app3a, app3d PASS); the power saving of icecpu_fpoll is not proven (one sample). |
| Boot & kernel | Boot speed | In progress | 70 % | install-6.7 (icess_ufswait=0 built in): root disk 102.7/102.9 s vs 107.0 s on 6.5 (-4.4 s); launchd 9.1/8.9 s; Finder 129.05/128.96 kernel s vs 133.3 s on 6.5 (i67t/i67u, 0z218, 0z220) |
| Boot & kernel | Safe run end (storage closed before hand-back) | Working | 95 % | The end-of-run Wi-Fi abort is gone (wifi1, allg1) and the use after free at a RAM run's end fixed (the station leaves before the driver exits; wifiend1 PASS); icepcie_stopsafe (built in since 7.6k): the run's end waits 12 s for the Wi-Fi driver and never powers PCIe0 down under it (rst1, rst2 PASS; kern-3 clean resets 5 of 5). Open: WindowServer exits with signal 11 after the GPU stops at a test run's end (test-only). |
| Boot & kernel | Kernel stack fix (panic after login) | Working | 100 % | Merged 82a4661a |
| Boot & kernel | Kernel memory leak after desktop | Working | 100 % | Fix (b) RamBlock kmem pages in hakios macos e72a980; zones flat on tablet |
| Boot & kernel | 4 KB-page table-size fix (sound/sensors panic) | Working | 100 % | 6a834431 in macos (merge7); audio + sensors + merge7 runs no SMMU panic |
| Boot & kernel | Kernel data-space limit raised | In progress | 50 % | Prelink fix 83f060b, unit tests pass |
| Boot & kernel | macOS 27.3 syscall gaps (pipe2, close-on-fork, fchflagsat/fsctlat) | Planned | 0 % | SURV8-B: yzddmr6 d46d254 + test program 81a2e7b (APSL). |
| Boot & kernel | Union lookup skips lower-volume symlinks (iceunion_lower) | Working | 90 % | Built in iceunion_lower=1 (`iceunion_lower=0` turns it off), kit2-saf2 dc8eb2fc (UniXNU native-union port, BSD-2-Clause-Patent). Proven by saf2b PASS (05 Dec 08:23, RAM boot): 'iceunion_lower=1' start line; iceunion_lower hid the lower symlinks of WebKit, SafariServices, JavaScriptCore and others (saf2a/saf2b); Safari launches. |
| Boot & kernel | Union readdir end-of-directory fix (iceunion_rdeof) | Working | 90 % | Built in iceunion_rdeof=1 (`iceunion_rdeof=0` turns it off), kit2-saf2 dc8eb2fc (UniXNU native-union port, BSD-2-Clause-Patent). Proven by saf2b PASS (05 Dec 08:23, RAM boot): 'iceunion_rdeof=1' start line; iceunion_rdeof lines in saf2b (e.g. CoreServices); Safari launches. |
| Boot & kernel | Union bulk directory reads (iceunion_bulk) | Working | 90 % | Built in iceunion_bulk=1 (`iceunion_bulk=0` turns it off), kit2-saf2 dc8eb2fc (UniXNU native-union port, BSD-2-Clause-Patent). Proven by saf2b PASS (05 Dec 08:23, RAM boot): 'iceunion_bulk=1' start line; iceunion_bulk lines in saf2b (QuartzCore.framework, Versions, Resources); Safari launches. |
| Boot & kernel | Code cleanup (other-device code out, no LLCC access) | In progress | 80 % | K4 / K5 proven on the tablet (app4b, app5a, app5b, app5c PASS, 5 Dec): the dormant POCO X5 Pro (redwood) drivers and 17 never-compiled files removed, 77 never-used words gone, no LLCC writes at all (only a wordless fatal snapshot stays), our own machine config ICELAND (config/MASTER.arm64.iceland) with Mac sizing and the MacOSX code-signing options. |
| Login & system | Background write storm after login | Working | 80 % | Stand-in list 2 built in (merge6): writes 2.5 GB to 1.3 GB per boot; top writers gone |
| Login & system | Password login to the desktop | Working | 90 % | autofix v2.2 (install-6.5): first-start auto-login kept, 0 login-window restarts, console 40 s after the wait (0z198); 6.8 regression: WindowServer abort loop (gpu-bundle-system hid the GPU plugin), removed in 6.8.1/6.8.2 |
| Login & system | Keychain and password changes | Blocked | 15 % | No password change can work: macOS checks it through the APFS volume keybag, which our Data store lacks (0z104). Login keychain opened with neither password (0z100); keychain query -25291 (0z174) / GAINS-28 B (kit2-fix8 93b40e8b): keystore answers as a Mac without a keybag (flags 0x4, lock state 0, aks_peruser); QEMU ON bar PASS; held i689t. / i689c on the tablet: 'state flags 0x4, lock state 0' seen; keychain behaviour not yet tested. / INSTALLED in 6.8.9: keystore answers as a Mac without a keybag. |
| Login & system | System Settings app | Working | 85 % | icewi_any built in (install-6.4/6.5): System Settings launches with 0 work-interval refusals (0z195) |
| Login & system | RAM and CPU use under load | In progress | 70 % | Riders in the install-7.6k kernel without their own gain proof, present in the kgst1 / wb1 / rst runs with no regression: icelite (spindump, tailspind and ReportMemoryException refused at exec, a stand-in answers), the vnode table at sheng's 32768, icemem_cwarn (a daemon going clean at 80 % of its inactive limit is warned), vm.kmem_alloc_failures by name. K2 app2b: icevm_idlec ran, 0 jetsam kills. |
| Login & system | Low CPU use at idle | In progress | 75 % | Interrupt conversions (dsp1b, wifi1, usb1, btt1, irqa1, pmt1; built in as argument set 2): the audio DSP, battery, Wi-Fi, USB, Bluetooth and video polls, 90-870 wakes a second each, now wait on interrupts; the GPU governor parks while idle. icequiet built in, new in install 7.6k (int4q PASS): no periodic statistics lines, the USB console carries no log. Earlier: iceidle=2: ~0.4-0.6 W less. Idle desktop calm: load < 1, no process > 1 % CPU (0z132), ~1 flip per minute (0z145). Touch doze: the chip refuses the command (0z128) |
| Login & system | Session survives idle (no lock, no restart) | In progress | 40 % | install-6.7: display dims and sleeps at ~834 s as wanted, loginwindow is NOT restarted and apps stay open (one WindowServer pid), but the session still locks ~5 s after display sleep although the keybag answers grace 'never' (i67t/i67u 2/2, 0z218, 0z220). 6.5 restarted loginwindow; kit2 (0z275): kernel panel-dark timer armed at 10 min (iceidle_panel), wake not yet tested by hand |
| Login & system | Safari | Working | 80 % | saf2b PASS (5 Dec, RAM boot): Safari launches on macOS for the first time, through the union lookup fixes (iceunion_lower, iceunion_rdeof, iceunion_bulk; UniXNU native-union, BSD-2-Clause-Patent) and the App cryptex volume (install 7.4: its own write range). Safari, WebKit GPU, Networking and WebContent stay up through 3 launches; int3a (5 Dec) PASS with caveats. In the kernel since install 7.5. |
| Login & system | Quiet installed system (no debug output) | Working | 90 % | icequiet built in, new in install 7.6k (QUIET8 / QUIET9; icequiet=0 is the off switch): int4q PASS 6 Dec: the periodic statistics and summary lines off, no Wi-Fi statistics, no GPU register trace once the GPU serves, the USB console carries no log and takes no command; icekmsg=0 on the line. Diagnostics stay for RAM boots. |
| Storage | System disk read and approved Data/log writes | Working | 100 % | WriteBooster on by default when the device reports it (stor-2; wb1 PASS 7 Dec: supported 1, enabled 1, flush 1). TRIM: iceufs_trim=1 built in since install 7.6k (trim1 PASS 7 Dec: unmap on LUN 0, 382 calls, 9.24 M pages (36 GB) in 14.4 s, 0 failed); it costs ~8-10 s at each Data mount; iceufs_trim=0 on the line turns it off. The transfer limit from our UFS host and LUN 0 (stor-1, icestor). The outside-the-slot hash is unchanged across runs. |
| Storage | Data store that keeps your changes | Working | 100 % | Install seed install61: 61 GiB Data, Cairo, auto-login, camera pre-approved; fresh + resume proven; RAM cost < 5 MB |
| Display & GPU | macOS desktop on the panel | Working | 100 % | Owner photos + webcam, every login run |
| Display & GPU | Full GPU acceleration for all apps (Metal) | In progress | 87 % | Dock, menu bar, widgets on the GPU; WindowServer submit cost 5.4 to 0.87 ms (wcscan=2, 0z148). Known failure: Photo Booth's Core Image kernels still fail to compile for Metal (2 errors, 0z115, 0z119). Shader cache: system cache view + Shader Cache app + root priming job proven (shc1/shc2, 0z239/0z241: 5,744 pipelines in 22 min) / 02 Dec: GPU address spaces 64 (icegpu_spaces, g3all); agx user client without default locking (g3all); nm2 cross-process shared events. |
| Display & GPU | System shader cache and priming (Shader Cache app) | Working | 85 % | sc3a / sc3bq PASS: the cache settles at ~134 s, no ShaderCacheWorker on later boots. NativeMetal's own disk cache is off on the line (nm-disk-cache=0, new in install 7.6k). |
| Display & GPU | Smooth motion (frames shown while moving) | In progress | 80 % | move1 fps_draw (RAM boots, 6-7 Dec): standard path 71.0 / 67.9 fps; WindowServer on NativeMetal with its render targets in system memory (t2sys) ~69.9 fps; the NM-only kern-3 kernel with the import cache walks on (i76r) 27.1, off (i76r0) 35.6 fps (+31 %). Install 7.6k: walks off on the line (iceagx_impclean=0 iceagx_impinval=0), 0045 WindowServer all-sysmem, 0046 FastSync, the vblank interrupt, the refresh lock and the DWB boost. Earlier: all late frames are WindowServer-side (fps1a); the VSync latch fix (nxb2q, -1.4 ms). |
| Display & GPU | 120 Hz panel by default | Working | 100 % | Lock at 8333.26 us = 120.00 Hz, phase error 0 us, 0 late (0z93); default since install-4 (0z94), still in install-6.3. 60 Hz pace kit gave fewer frames (0z177) |
| Display & GPU | Direct scan-out (no per-frame copy) | In progress | 85 % | 0 copied swaps in every run (0z93). Known failure: the shown buffer is handed back at its latch and redrawn while still on screen in 0.6-1 % of move frames (0z177) |
| Display & GPU | No picture glitches while moving windows | Working | 85 % | Root cause found and fixed: the A840 shader immediates were loaded with CP_LOAD_STATE6 instead of through the shader preamble. NativeMetal patch 0044 (after Mesa's load_shader_consts_via_preamble; filipnavara 4b41aac01a, breezecz b9c9743 / NativeMetal PR #69; MIT) in the GPU add-on. RAM-boot proofs 7-8 Dec: imp1 webcam CLEAN; imps1 9 of 9 scan-out shots CLEAN; imp0 (0044 off) brings the trails, the dark Settings background, woven menu leftovers and the frozen Finder bar back (A/B); i76g2 picture clean including 4 overview cycles. In install 7.6k (add-on fast-1). |
| Display & GPU | Retina 2x (looks like 1696x1200) | Working | 100 % | 2x built in on macos (merge7 run: 315 dpi line) |
| Display & GPU | Other resolutions (scaled modes) | Deferred | 30 % | Mode list + CPU/DPU scalers built; WindowServer never picked a scaled mode |
| Display & GPU | A840 GPU service with Turnip and speed scaling | Working | 100 % | DCVS 160-1200 MHz; UI floor 1000 MHz on the line since 7.3 (built-in default 726); DCVS park (iceset set 2); icegpu_dwb built in (app3a, 5 Dec): the GPU held at 826 MHz or more for 200 ms after a swap missed its flip. Its power cost is one sample only (app3d / app3e: at most ~100 mA, a saving not proven). |
| Display & GPU | Still wallpaper (no Aerial video using RAM) | Working | 85 % | Still wallpaper + Aerial refused, installed with 6.4 (0z195); store set, WallpaperAgent left running |
| Display & GPU | Icon cache refresh after GPU updates | Working | 95 % | icons v2 in install-6.4/6.5: boot 1 recorded (unreadable paths skipped, not a failure), boot 2 stores kept (0z195) |
| Display & GPU | Hardware video decode (QcomIris) | In progress | 60 % | k1v (0z274): H.264 720p hardware DECODED on the tablet (exit 0 in 4 s) with the RSC drv-2 fix; the k1t panic (0z268/0z271) was the driver reading the DRV-0 RSC window. HEVC10 clip refused by avconvert (exit 205, no crash) |
| Display & GPU | Reduce Transparency (fewer blur waits) | Working | 95 % | install-6.5 (0z198): Reduce Transparency set before the session, read back [1]; second boot left alone |
| Display & GPU | External display over USB-C DisplayPort (dock / TV) | In progress | 70 % | macOS desktop on the TV at 1080p60: all1dp (HBR 2.7 x2) and all1dp2 / dpa runs (HBR2 5.4 x2), first plug and flipped replug every time; Linux-style rate choice (icedp_rate_try=hbr2, fallback kept); unplug seen (seq DOWN) in the driver capture. |
| Display & GPU | Mirror Displays (built-in + external show the same picture) | Blocked | 0 % | Owner, 08 Dec on install-7.7: choosing mirroring leaves only the built-in screen showing; Extended mode shows the external screen (with glitches). |
| Display & GPU | NativeMetal draws on the A840 (M4, under tablet Linux) | Working | 100 % | m4kit2 (05 Dec 03:32, tablet Arch drm/msm): 10/10 cases bit-exact NativeMetal == Turnip == reference (lite 6 + tri_sysmem, tri_gmem, cs_ssbo, msaa4x within the documented tolerance), 0 protect/fault/hang. m4kit3: BC1/BC3/BC7 PASS bit-exact; its queue fault was reproduced and fixed (m4kit3b: patch 0012 + CP_WAIT_FOR_ME = 0013, PASS). |
| Display & GPU | NativeMetal Metal work inside macOS (M5 test client) | Working | 85 % | m5cg (05 Dec 06:19, RAM boot, add-on addon-kit2-m5-3g, bundle from CI 47474844692 = patches 0012+0013, nm-a840 3f659db): all 8 nmm5 steps PASS (device, buffer, blit, compute, queue 32 CBs / queue-one / queue-split / queue-serial 0 bad words) + window step 597 frames, 596 presented calls, 39/39 pixel checks; 0 nmm5 PAC kill; nmgb overall PASS but exits 137 (old client exit() PAC kill). Test clients only; WindowServer stays on AdrenoMetal. Not installed. |
| Display & GPU | WindowServer on NativeMetal | Working | 85 % | The NM-only WindowServer route is the kernel default since kern-2 (agx-nmone; agx-nmone=0 restores the AdrenoMetal fallback): kgst1 PASS 7 Dec (WindowServer and every listed process on NMAdrenoMetal, GetStatus built in, no fallback, no agx words on the line); the picture clean with 0044 (imp1 / imps1). wsnm4 (5 Dec) was the first WindowServer on NativeMetal. Known: WindowServer exits with signal 11 after the GPU stops at a test run's end (every run; test teardown only). |
| Display & GPU | Compositor worker QoS (KIT3 G-1) | In progress | 50 % | In the GPU add-on base since install 7.3 (addon-kit2-g3-1, iceland-gpu-userland kit2-g3 7ca67e82; after AdrenoMetal #84 and UniXNU #346, MIT / BSD-2-Clause-Patent) and carried by fast-1: the render server's runtime workers at user-interactive QoS, the encoder's real-time policy, Turnip's fence watcher at its caller's QoS. |
| Input | Keyboard (no Setup Assistant prompt) | Working | 100 % | Keyboard ID fix: no Keyboard Setup Assistant |
| Input | Native touchscreen (taps, drags) | Working | 90 % | Owner 'Touches working fine'; firmware now loads from the Data add-on (0z103); 2982 reads, 0 resets (0z121); the gesture player drives it (0z162) |
| Input | Power and volume keys | In progress | 80 % | icehid_power=2 built in (6.4): power key short = lock, long = dialog, set up on every boot |
| Input | Brightness control and auto-brightness | Working | 85 % | install-6.5 (0z198): macOS's corebrightnessd drives IcelandBacklight natively (told hv_vmm_present 0); 72/72 and 68/68 requests set a level in i65t/i65u, idle dim ramp works |
| Input | Stylus (NT36536 pressure, tilt, barrel buttons) as a HID pen | In progress | 30 % | S18-PEN: published as a HID pen behind icepen=1; off by default in install 7.16r5e (self-test and finger regression only: no pen to test with). |
| Connectivity | Wi-Fi joins your network | Working | 100 % | Joins every boot of install-6.2e/6.3; the 'radio address refused' DHCP race is fixed by a retry (7d548777, 0z132, 0z134) |
| Connectivity | Wi-Fi internet for macOS apps | Working | 90 % | Since 2 Dec, in the kernels of install 7.5 and 7.6k: the join race fix (icewifi_race), PHY mode and rate from the station (icewifi_phy), the driver loop never busy (icewifi_spin; wifi1d: 10 s step max ~15 k instead of ~595 k), peer id 0 lookups (iceath_pid0), the rx watchdog (icewifi_rxwd: joined with nothing received for 8 s is a lost link; wifi1f), the station leaves before the driver exits (wifiend1). Known: the WCN7860 firmware hangs in 3 of 203 runs (at the run's end it sometimes never answers WLAN mode OFF; icepcie_stopsafe keeps PCIe0 powered under it). Earlier: DHCP and SSH over Wi-Fi every boot of install-6.2e/6.3 (0z134, 0z135); 2.4 GHz upload 23 Mbit/s survives queue-full (17 Nov); 27 Nov: macOS Wi-Fi menu (sheng IO80211 route) in 6.8.7, join gaps (TKIP/WPA caps, CHANNELS_INFO) in 6.8.8: owner: Wi-Fi connected normally on the 6.8.8 kernel base (uh4 RAM boot, 27 Nov) / 05 Dec: K3 app3d icewifi_ps=1 (power save on, 100 ms) PASS on the tablet (RAM boot); R33: our 4 live defaults already equal the owner's Linux -> rename only. / Known failure (intermittent): saf2a (05 Dec 08:01) Wi-Fi rejoin by airportd at 118 s left rx dead (bytes in stuck at 772, DHCP failed, self-assigned); same path fine in app4b and saf2b. |
| Connectivity | Wi-Fi on 5 GHz | In progress | 45 % | HT20: joins, send queue never jams, 0 firmware resets (0z114). HT40: half the frames unacked at -75 dBm (0z101). Throughput never measured; not on the installed line |
| Connectivity | SSH into macOS (key-only, over Wi-Fi) | Working | 95 % | Key login over Wi-Fi on install-6.2e and install-6.3 (0z132, 0z134); sshd key-only, passwords refused (0z135) |
| Connectivity | Bluetooth | Working | 90 % | bluetoothd On in install-6.x (0z121, 0z135); 3 BT off/on cycles keep one bluetoothd (icebt_tenc=3, 0z96), so the off crash is gone |
| Connectivity | Bluetooth classic pairing (phone, TV) | Working | 85 % | A Pixel 8 Pro and a Samsung TV paired (link key, encryption on, 'Connected') on install-6.3's kernel (0z136); classic links receive data (0z137) |
| Connectivity | BLE keyboard and mouse pairing | Working | 90 % | btm1a (5 Dec, owner present): a BLE mouse (BT 5.0 mode) pairs, moves the pointer and clicks with icebt_lerdy=1 (built in, new in install 7.6k): an LE peer with data length extension reaches GATT. Earlier: l7bt3 (25 Nov, 0z242): owner paired a BLE keyboard and mouse and both work; macOS shows 'Wireless Keyboard' connected, HID over BLE, no panic. The l7bt2 _Block_copy panic is fixed (libclosure signed descriptors, 2311a987) / GAINS-28 C (kit2-fix8 7d87d4a0): LE event mask 0x0086fa7f ORed in, LE 2M kept (default lemask 0x31); held i689t. / i689c on the tablet: 'lemask 49' (LE mask in), no BLE device paired in that run. / INSTALLED in 6.8.9: LE event mask 0x0086fa7f (lemask 49). |
| Connectivity | USB device mode (tablet as a USB device to the PC; console) | Working | 100 % | XNU's own driver on the tablet's DWC3 (usbcon-1, 14 Nov); iceusb=1 in every build; it carries the USB console every tablet run is read from |
| Connectivity | USB host / OTG, Type-C roles, USB-C DP out, USB HID | Working | 85 % | uh11 / uh11d (29 Nov 2026, owner present): a USB 3 stick enumerated at 5 Gbps and showed on the desktop, a keyboard at 12 Mbps; USB poll tiers and the DWC3 interrupt built in (usb1 PASS). Type-C display out: see the external display row (dp-out). |
| Connectivity | DisplayPort out with docks that do not power the tablet | In progress | 60 % | In the install-7.16r5e kernel (INST17R5 A1 / A2 / A3): icebatt_otgfast gives VBUS at once to an unpowered sink partner (never when a fresh UCSI status shows a contract the tablet sinks from), iceusb_ucsiev passes a new UCSI connector status to the USB thread and the VBUS rule at once, icedpo_nomode publishes no usable mode for an unplugged output. |
| Connectivity | Wi-Fi transmit power from the firmware's regulatory domain, receive batching | In progress | 60 % | In the install-7.16r5e kernel: icewifi_regpwr (the firmware's own domain gives the power, never 0 dBm), icewifi_smps and icewifi_vhtcap readers, icewifi_rxbatch 64 on the queue-and-flush path (each frame queued on the input queue and flushed once per driver pass; =0 is the old path). |
| Audio | Sound from the speakers | Working | 85 % | Speakers through the audio DSP with per-stream ownership and volume (AUD2); the DSP stop crash fixed by icedsp_holdclk (g3dsp, g3all; stop acknowledged in 98 ms); no LLCC access at all (K4). |
| Audio | Microphone | Working | 70 % | macOS recorded 30 s via CoreAudio (run B3): no dropouts, byte-identical WAV sent to owner; bottom mic only |
| Audio | 24 MHz timebase (sheng way) | Working | 100 % | icetb24=1 built in (macos e355b611): 24 MHz over 19.2 MHz; tablet run m8-tb24-login-1 PASS with no word on the line; fixed the recording dropouts; kit2 K5 timebase-user on the tablet (0z275): user routines changed 4, 0 traps/min, time correct |
| Audio | Sound to the TV over DisplayPort / HDMI | In progress | 75 % | dpa1s: converter offers LPCM 2ch 32/44.1/48 kHz; dpa2s: kernel tone through ADSP DISPLAY_PORT_RX_0, 10 clear beeps at both plugs (owner); dpa3s: macOS "DisplayPort" output in Sound settings (transport DisplayPort, default output), real Mac audio played (3-4 s alert sounds, 0 lost), volume slider drives it, clean unpublish at unplug; no ADSP stop / PRM release. Installed in 7.2/7.3 (icedpa=79). |
| Audio | Audio DSP stops cleanly (no fatal at the timed-sound stop) | Working | 95 % | g3dsp / g3all (2 Dec 2026): icedsp_holdclk holds the TDM clock across graph closes (after yzddmr6 ErhaiAudio): "stop asked first ... acknowledged after 98 ms" instead of "Island SCID 12 is not configured". On the install line since 7.1 (icekit3=59). |
| Sensors | Ambient light sensor | In progress | 60 % | Works with the sensor words (2194 samples, 9-24 lux), but the sensor hub is left off the installed line: it refuses to share the ADSP with audio (0z96, 0z123) |
| Sensors | Motion sensors and rotation | In progress | 45 % | Accel, gyro, mag, proximity, hall read on tablet (16 Nov); left off the installed line with the light sensor (ADSP shared with audio, 0z96, 0z123) |
| Sensors | Lid / cover sensor (read only) | In progress | 40 % | K3 app3a (05 Dec, RAM boot): icelid reads TLMM 98, level 1 = open; read only, no writes. Closed state not seen; no macOS clamshell action yet. |
| Power | Battery in macOS + charging under macOS | In progress | 70 % | icebatt=6 turned charging on: +0.3-0.5 A on the PC port, +1.19 A while dark (0z96). Gauge read on the tablet in K3 app3a (05 Dec, RAM boot): icebat_hlth and icebat_avg lines seen (see the battery-health row). Battery floor for test runs now 10 % (owner, 05 Dec). |
| Power | Display sleep and touch wake | In progress | 75 % | Display darks on idle (0z96) and woke on a key (0z121), but in owner boots the power key, touch and volume did not wake it (0z97, 0z102). icewake fix built into install-6.3, not yet seen (0z135) |
| Power | System sleep | In progress | 10 % | w6-sleep lane: 7 commits, icesleep1 run A3 PASS but no sleep entry seen (0z84); left out of install-5 as unproven (0z96) |
| Power | Performance and thermals | Working | 90 % | Ceiling built in: die <90 C (was 101 C); skin/board/xo thermistors armed (52 approved writes); stock shell gears from the front model; moderate pressure seen by thermalmonitord. K3 app3a (05 Dec, RAM boot): icetsens_rr line seen, 0 panics. |
| Power | Polls turned into interrupts (sheng / piano way) | Working | 90 % | iceset set 2 built in (install 7.0b+): DSP IPCC (~900 fewer wakes/s), Wi-Fi iMSI, USB tiers + irq (~65/s), BT irq (~6-7 wakes/s), thermal TSENS irq, video park + irq, GPU DCVS park, ramp. allg1 PASS (all ten attach). |
| Power | Cluster idle states (our PSCI, iceidle=3) | In progress | 35 % | D5 code and QEMU bars PASS (05 Dec 07:49): kit2-d5 aafd0857 on 41d62b17, opt-in iceidle=3, our PSCI states only (CL5 0x01000054 from our DT, SS3 never asked); kernel.macho 7efe624f. Cluster entries are only provable on the tablet; d5soak (line 949 B, iceidle=3 iceidle_panel=1) held for the daytime slot. |
| Power | Battery health and cycle count | Working | 70 % | K3 app3a (5 Dec, RAM boot): icebat_hlth cycles 5, full charge 13794, health 100 %; icebat_avg line seen; 0 panics. In the kernel since install 7.5. |
| Camera | Camera sensors detected | Working | 100 % | Both sensors answer |
| Camera | Camera frames (raw + colour) | Working | 100 % | Through macOS CoreMediaIO: 150 pictures in 4.1-4.3 s, JPEGs out (cam5/cam6; again in cam13-cam17, 0z105, 0z115) |
| Camera | Camera in macOS apps (FaceTime, Photo Booth) | In progress | 88 % | Camera driver streams on the tablet (i687f + i688t on the 6.8.8 kernel, 27 Nov: ~29 fps, photo saved) after the ldr/str SMMU fix (0z330); Photo Booth still stops on the Core Image CIKL->Metal error / i689c (28 Nov, 0z373): Photo Booth CIKL FIXED: CIKL kernels and Photo Booth's fisheye.cikernel compile and render, 0 Sampler_h errors; Photo Booth's 7 distortion effects render (were blank on the old add-on), 15 of 16 effect files OK; Photo Booth stays up 45 s with no crash, camera streams under it (~28 fps). New: ~30/s CoreImage 'destination is nil' (preview target) / INSTALLED in install-6.8.9 (0z376): i689r RAM test 16 of 16 Photo Booth effect files render, Photo Booth stable. |
| Camera | Sensor re-start: PLLs reset first, anti-banding exposure | In progress | 60 % | icecam_pllreset puts the sensor PLLs back into reset before a re-start and icecam_band picks an exposure that avoids banding under mains light (S18-CAM); in the install-7.16r5e kernel. |
| Apps | Install third-party apps (.app/.dmg/.zip, .pkg, Homebrew, App Store) | Not started | 20 % | SURV8-B code read: kernel has code signing, disk images, Gatekeeper/quarantine on; no install daemon denied. Nothing tried on the tablet. |
| Sensors and power | Deeper system sleep (PSCI system state, PMIC RTC alarm wake) | In progress | 30 % | icesleep_deep behind one master word (icesleep_deep_depth: 1 core, 2 cluster, 3 system), with RPMh counters and a wake log; off by default in install 7.16r5e after the 16 Dec RAM results. |
| `w727f` (`689ad12b`, `ath12k-w727` `878bce6d`, `W=cb2a3cda`) | 25 Dec 2026 | **PASS (36/36 + 420 s USB console)** | `26C91` `text-fixup0` `5e8a68c` applied; 100% DPU zero-copy `'BGRA'` (`0` CPU copies, `WindowServer` 0.6% CPU); `awdl0` `IFEF_AWDL` `0x003e0000` + `ath12k` AWDL runtime active (`state enabled=1`, 0 PAC faults, 0 RDDMs); `maxvnodes=78848`; `vm_compressor=4`; `adid` & `amsaccountsd` live; `iceiris_enc=1`; `en0` ping 10/10; Chrome headless PASS; flashed `install-7.27r2-sipoff` (`s4-slot-i799`, `outside v2 = 68fa088a`, `ro-baseline` PASS). |
| `w728a` (`f41017d7`, `qcomiris-w728` `46962ccd`, `ath12k-w727` `878bce6d`, `INSTALLCAND-728`, `W=c8b7511e`) | 26 Dec 2026 | **PASS (37/37 + 420 s USB console)** | Continuity RPA + 16-slot ext-adv active (`icebt_rpa_adv=1`); `oppo-cs107` CS bitmap protection + `text-fixup0` `5e8a68c`; 100% DPU zero-copy `'BGRA'` (`657/657` frames, `0` copies, `WindowServer` 0.7% CPU); `awdl0` `IFEF_AWDL` + `ath12k` AWDL active (`0` RDDMs); `iceiris_enc=1` (`qcomiris-w728`); `adid` & `amsaccountsd` + `AppleAuthStore` PRs `#6`–`#10` live; `en0` ping 10/10; Chrome headless PASS; flashed `install-7.28-sipoff` (`s4-slot-i800`, `outside v2 = 68fa088a`, `ro-baseline` PASS). |
