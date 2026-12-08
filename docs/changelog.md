# Changelog

## 8 December 2026: install 7.6k

The published kernel moves from install 7.2 / 7.3's (`kit2-dpa3` 83ad67cd) to install 7.6k's (`kern-4` f0c52b1b).
`patches/xnu-12377/` and `drivers/xnu/` are regenerated from it against the same base (99 commits on top of
83ad67cd; the reconstruction from base + drivers + series is checked identical to the source tree). `drivers/storage/`
now holds the sources of the storage archive the 7.6k kernel links (hakios-macos `stor-1` e2e68e6, archive 150cc5aa),
and the RamBlock change is one patch up to ice3. `configs/` carries the 7.6k line, ADT variant and GPU add-on pins;
`scripts/install/7.6k/` is the kit that built and wrote it.

Install 7.6k was written on 8 Dec 2026 with the owner's approval: one range at the macOS boot slot, read back equal
(748715ce), the rest of the storage checked unchanged (the post-write comparison flags two expected rows: the old
whole-disk hash includes the slot, and LUN 0 enumerated under another device name), the write protection re-armed.
The owner chose to write it without a RAM proof of the exact combination; every part of it was proven in RAM boots
before (below). Install 7.5 is kept as the rollback (`scripts/install/7.6k/s4-slot-i76kback-local.sh`, with its own
owner word).

| Install | Date | Kernel | GPU add-on | Line |
| --- | --- | --- | --- | --- |
| 7.4 | 2 Dec, 13:50 | `kit2-app1` a6ab569b (7.3's + the App cryptex mount + `dyld-align16k`) | g3-1 | 7.3's + `dyld-align16k=1 winid=1`; plus a second range: the App cryptex volume (Safari) |
| 7.4d, 7.4e | 2 Dec, 14:30 / 14:47 | as 7.4 | g3-1 | Safari diagnosis slots (`applog`; 7.4e without `dyld-align16k`) |
| 7.5 | 5 Dec, 19:41 | `kit2-int3-k5` db6b4ece (K3-K5 cleanup, Safari union fixes, Wi-Fi fixes) | g3-1 | 7.4e's without the diagnosis words, + `icewk_map=1` (890 B) |
| 7.6 | built 7 Dec, not written | `kern-3` 36ad6e3f | align-1 | 7.5's + `nm-disk-cache=0 icekmsg=0` (916 B) |
| **7.6k** (installed) | 8 Dec | `kern-4` f0c52b1b (kern-3 + TRIM built in) | **fast-1** | 7.6's + `iceagx_impclean=0 iceagx_impinval=0` (952 B) |

### What works now that did not on 2 Dec

- **No more picture glitches while moving windows.** Root cause: the A840's shader immediates were loaded with
  CP_LOAD_STATE6 instead of through the shader preamble. NativeMetal patch 0044 (after Mesa's
  `load_shader_consts_via_preamble`; filipnavara 4b41aac01a, breezecz b9c9743 / NativeMetal PR #69; MIT) fixes it.
  RAM-boot proofs 7-8 Dec: imp1 webcam clean; imps1 9 of 9 scan-out shots clean; imp0 (0044 off) brings the trails,
  the dark Settings background, woven menu leftovers and the frozen Finder bar back (A/B); i76g2 clean including four
  Mission Control cycles.
- **WindowServer on NativeMetal by default.** The kernel routes every process to NativeMetal's Metal plug-in
  (`agx-nmone`, `agx-nmone=0` restores the AdrenoMetal fallback; kgst1 PASS), GetStatus is served by default, and the
  kernel answers the fast paths NativeMetal asks for (status page, methods 19 / 20 / 21, batched manifest cleaning:
  KFP). The add-on (`addon-kit2-fast-1`) carries NativeMetal with 0044, 0045 (WindowServer's render targets in system
  memory, the t2sys method) and 0046 (FastSync on, NativeMetal PR #69).
- **Faster drawing.** move1 `fps_draw` in RAM boots: the standard path 71.0 / 67.9 fps; WindowServer on NativeMetal
  with system-memory targets (t2sys) ~69.9 fps; the NM-only kernel with the import cache walks on 27.1, off 35.6 fps
  (+31 %, runs i76r / i76r0). 7.6k turns the walks off on the line; the vblank interrupt, the refresh lock and the
  GPU boost after a missed flip (`icegpu_dwb`) are in.
- **Storage.** WriteBooster on by default when the device reports it (stor-2; wb1: supported, enabled, flush on);
  TRIM: `iceufs_trim=1` built in, the Data store's freed pages are unmapped at each Data mount (trim1 PASS: 382 calls,
  9.24 M pages (36 GB) in 14.4 s, 0 failed; ~8-10 s at each mount, `iceufs_trim=0` turns it off; method after
  yzddmr6/onepluspad-2pro-macos c7c8bc3); the transfer limit from our UFS host and LUN 0 (`icestor`, method after
  UniXNU-caihong); a write's data stay in the cache (`iceufs_wkeep`, after ShengUfs c1ec2b5).
- **Safari launches** (saf2b, 5 Dec, the first time on this port): the union lookup fixes `iceunion_lower`,
  `iceunion_rdeof` and `iceunion_bulk` (ports of UniXNU's native-union commits, BSD-2-Clause-Patent) and the App
  cryptex volume (install 7.4); `icewk_map=1` leaves the Sandbox out of GPU-bundle exec maps. Safari, WebKit GPU,
  Networking and WebContent stay up through three launches.
- **Wi-Fi.** The join race (`icewifi_race`), PHY mode and rate from the station (`icewifi_phy`), the driver loop never
  busy (`icewifi_spin`: 10 s step max ~15 k instead of ~595 k, wifi1d), peer id 0 lookups (`iceath_pid0`), the rx
  watchdog (`icewifi_rxwd`: joined with nothing received for 8 s is a lost link, 12 joins from each lease; wifi1f), the
  station leaves before the driver's exit at a run's end (WIFIEND: a use after free; wifiend1 PASS), and
  `icepcie_stopsafe`: the run's end waits 12 s for the Wi-Fi driver and never powers PCIe0 down under it (rst1, rst2).
- **Bluetooth LE mouse.** `icebt_lerdy=1`: an LE peer with data length extension reaches GATT (btm1a, owner present:
  pointer moves and clicks).
- **A quiet installed system.** `icequiet` built in (QUIET8 / QUIET9, int4q PASS): no periodic statistics, Wi-Fi
  statistics or GPU register trace, the USB console carries no log; `icekmsg=0` on the line. Diagnostics stay for RAM
  boots (`icequiet=0`).
- **Cleanup (K4 / K5, app4b and app5a-c PASS).** The dormant POCO X5 Pro (redwood) drivers and 17 never-compiled
  files removed, 77 never-used words gone, no LLCC write at all (the island programming removed; only a wordless fatal
  snapshot stays), our own machine config `ICELAND` (`config/MASTER.arm64.iceland`) with Mac sizing and the MacOSX
  code-signing options. `icellcc_island` is gone with it.
- **CPU, battery, memory.** `icecpu_fpoll` (the CPU load polled every 8 ms while drawing), `icesched_uitg`
  (WindowServer's thread groups UI-critical), `icewi_tgrel`, `icetsens_rr`, `icebat_hlth` (battery health, cycles and
  learnt full charge in macOS), `icelid` (the cover switch, read only); `icelite` (spindump, tailspind and
  ReportMemoryException refused at exec, a stand-in answers), the vnode table at sheng's 32768, `icemem_cwarn`
  (written fresh from facts of a GPL source; no GPL code), `vm.kmem_alloc_failures` and the shared-region unnest
  counters by name; `icetouchlat` (touch-to-display latency, read by name) and `icewsmt` (a RAM-boot sampler of
  WindowServer's main thread, off by default).

### In the kernel but off by default (or off on the line)

| Word | Why it is off |
| --- | --- |
| `iceagx_impclean`, `iceagx_impinval` (KFIX / KINV) | built in, `=0` on the 7.6k line: no visible gain (video A/B SAME) and the walks cost 3-5 ms a WindowServer submit; off = +31 % frames |
| `iceswap` | storage-writing: swap needs its word (not built in) |
| `icewifi_cc` | the firmware asked for the line's country first: not built in |
| `icewsmt` | a probe for RAM boots |
| `dyld-align16k` | 16 KiB-aligned dyld reservations (UniXNU PR #345): cleared as a Safari cause, not on the line |
| `iceagx_rwsnoop` (KIT3 G3) | its coherence probe does not pass on this SoC, so it never acts |
| `icetouch_irq`, `icebtn_irq` | proven idle and attached; taps and key presses need an attended test |
| `icep2`, `icegl4_log` | the display waits for the swap's own GPU fence: harmless, no measured gain |
| `icecpu_floor0`, `icecpu_keyboost` (and `icegpu_uifloor` above 1000 MHz) | small fps gain for ~1-2 W while animating |
| the FT1 / FPS1 frame-time probes, `icecallout`, `icedp_census`, `icedp_i2ctest` | measurement only |

### Known issues

- **WCN7860 firmware hang in 3 of 203 runs**: at a run's end the Wi-Fi firmware sometimes never answers WLAN mode
  OFF; `icepcie_stopsafe` keeps PCIe0 powered under the driver so the run ends without a crash, but the hang itself
  is open. An rx stall after an airportd rejoin was also seen twice (saf2a, d5soak); `icewifi_rxwd` now treats it as a
  lost link.
- **WindowServer crash at the end of a test run**: WindowServer exits with signal 11 after the GPU stops at the
  test-only reset-after timer (every run). Open, low priority.
- **`icevm16`** (16 KiB placement in 64-bit user maps) is built in, but m16a found 108 WebContent mappings not on
  16 KiB (Safari ran); under review.
- **TRIM** costs ~8-10 s at each Data mount; `iceufs_trim=0` on the line turns it off.
- The glitch fix's proof for live menu and drag drawing is of medium confidence (the shots are taken after the
  action); the fps of the full 7.6k combination (0044 + 0045 + 0046, walks off) has not been measured in one run.
- **DisplayPort audio is only partly proven** (dpa3s) and the external display is tested with one dock; see 2 Dec
  below.
- Not changed: system sleep, the APFS volume keybag (password changes, keychain), the Photo Booth viewfinder fix (not
  on the line), Wi-Fi HT40, the light and motion sensors on the line, Safari page loads over Wi-Fi (not tested).

### Tried and not merged

`devs-1` (variable refresh `icevrr`, USB host LPM off), `kern-5u` and the other lanes after kern-4 (unfinished); the
GPU add-ons perf-1, a7w-1, mesaup-1 and nmone-1 (SAME on video); GPL-derived branches (private, never published).

## 2 December 2026, later: install 7.3

Install 7.3 = install 7.2 with two changes, written on 2 Dec 2026 ~10:26 (owner approved; read back a294439a, the
rest of the storage unchanged, write protection re-armed):

- the GPU user-space add-on `addon-kit2-g3-1` (built by iceland-gpu-userland branch `kit2-g3` 7ca67e82, CI run
  [46836621099](https://github.com/mzakamin-hub/iceland-gpu-userland/actions/runs/46836621099); hashes in
  `configs/gpu-addon.pins`): KIT3 G-1, the compositor worker QoS after AdrenoMetal #84 and UniXNU #346 (MIT /
  BSD-2-Clause-Patent): the render server's runtime workers at user-interactive QoS, the encoder's real-time policy,
  Turnip's fence watcher at its caller's QoS;
- the GPU UI floor at 1000 MHz on the line (`icegpu_uifloor=1000`; the built-in default stays 726 MHz):
  `configs/install-7.3-kernel-args.toml` (59 words, 870 bytes).

The kernel is unchanged (83ad67cd, the same `patches/xnu-12377/`). Neither change was run on the tablet before the
write (the owner's call: the baseline run b72 was aborted when the owner restarted the tablet, and the floor run gfl1
and the add-on run g1u were not run). The first boot re-primes the shader caches for the new GPU binaries. Install 7.2
is kept on the PC and the tablet as the rollback (`scripts/install/7.3/s4-slot-i720back-local.sh`, with its own owner
word). 7.3's line is in this repository's history (commit 7b1c951).

| Install | Date | Kernel | GPU add-on | Line |
| --- | --- | --- | --- | --- |
| 7.3 | 2 Dec, ~10:26 | `kit2-dpa3` 83ad67cd (as 7.2) | g3-1 | 7.2's + `icegpu_uifloor=1000` |

## 2 December 2026: the install-7.2 kernel

The published kernel moves from install 6.9's (642f4b87, 30 Nov) to install 7.2's (`kit2-dpa3` 83ad67cd).
`patches/xnu-12377/` and `drivers/xnu/` are regenerated from it against the same base. The separate next-kernel
series (`patches/xnu-12377-next/`, the lanes on kit2-int3 d54d5da9) is retired: every lane of it is inside the
install-7.2 kernel and was tested and installed since; it stays in this repository's history at commit 0d9d074.
`drivers/storage/` now holds the storage sources the install-7.2 kernel actually links (hakios-macos `k1-coll`
868dd143: the verified-root table-page cache `VrootTableCache.h`, the UFS store's cached writes) and the RamBlock
change as a patch (`drivers/storage/ramblock/`); the first publication carried an older revision of them.

### Installs since the first publication

| Install | Date | Kernel | GPU add-on | Line |
| --- | --- | --- | --- | --- |
| 6.10 | 30 Nov | `kit2-final1` 650e6fef (6.9 + the next-kernel lanes + FINAL1) | gpu3-1 | the tested final1 line without the Wi-Fi power-save words |
| 7.0b | 1 Dec | `kit2-all` b5294060 (the merge below) | nm2-1 | + the gains set (`iceset=10`), DisplayPort out at HBR2 first |
| 7.1 | 2 Dec | `kit2-g3` e49591f0 (+ KIT3) | nm2-1 | + `icekit3=59` |
| 7.2 | 2 Dec, 09:29 | `kit2-dpa3` 83ad67cd (+ DisplayPort audio) | nm2-1 | + `icedpa=79` |

Each install writes one range (the macOS boot slot) with the owner's approval, reads it back and re-arms the storage
write protection; the rest of the tablet's storage is checked unchanged. Install 7.2 was written and read back on
2 Dec 2026. The owner then deleted the older install images and backups (6.9 to 7.1), so the 7.2 kit's rollback
script (`scripts/install/7.2/`, to 7.1) has nothing to write back.

### What works now that did not on 30 Nov

- **External display.** DisplayPort alt mode over USB-C through a DP-to-HDMI dock: the PD notification decode
  (the SVID is in the high half of Linux's word), the SBU mux on the WCD9395 over the SE-DMA I2C engine, AUX in Linux's
  order and retry policy, EDID and CTA-861 parsing, the mode pick within the link and TMDS budgets, the QMP PHY and
  link training with fallback, the DPU's second pipe (SSPP DMA -> LM -> PINGPONG -> INTF_0) from a RAM framebuffer,
  and macOS's second display with the link's real mode list. Proven with the owner present: 1920x1080 at 60 Hz at
  2.7 and at 5.4 Gbit/s a lane (HBR2) x 2 lanes, the macOS desktop extended onto the monitor, both plug orientations,
  re-plug and unplug (runs dp9s2, all1dp, all1dp2).
- **DisplayPort / HDMI audio.** The sink's CTA audio capabilities, the DP controller's audio SDPs, ACR and engine
  (DPA1); the ADSP's DISPLAY_PORT_RX_0 graph fed from the kernel (DPA2, run dpa2s, a full PASS: a test tone, 10
  beeps on the TV at the first plug and again after the flipped re-plug); a macOS output device "DisplayPort" fed by
  macOS's own audio (DPA3, run dpa3s, PARTIAL). Proven in dpa3s's log: the device published (transport DisplayPort,
  the default output), two macOS playbacks on the first plug (3.3 s and 3.9 s, 47-48 k frames a second, 0 late,
  0 lost), the volume slider driving it (-16 to -39.75 dB), a clean unpublish at HPD low before the engine went off.
  Not in the log yet: continuous play of 10 s or more, mute, unplug while playing, playback on the second plug and
  the switch to the speakers (reported by the owner, not logged). 2-channel LPCM at 48 kHz. No PRM release and never
  an ADSP stop on this path.
- **The audio DSP stop crash is fixed.** At the end of a timed sound the DSP went fatal ("Island SCID 12 is not
  configured"): the LLCC island slice cannot be programmed under the hypervisor (its per-bank pages abort), so the TDM
  clock vote is now held across graph closes while the island is not set up (`icedsp_holdclk`, after yzddmr6's
  ErhaiAudio). The stop is acknowledged after ~98 ms (runs g3dsp, g3all).
- **Interrupts instead of polling.** A shared interrupt helper (`osfmk/arm64/iceirq*`, a port of piano's PianoIrq)
  with every GIC line routed to CPU0, shared level lines, the TLMM summary line and the PMIC arbiter's summary line.
  Converted on the tablet: the audio DSP and battery doorbells (IPCC; the DSP thread from ~800-870 to ~26-33 wakes a
  second, the battery thread from ~95 to ~1.2), Wi-Fi (PCIe iMSI; the pump from ~760-800 to ~34 a second),
  USB (DWC3 with piano's poll tiers; ~210 to ~65 passes a second), Bluetooth (UART and RX wake; ~90 to ~5),
  the thermal sensors' thresholds (all seven TSENS controllers), the video interrupt and a parked video poll, and the
  GPU frequency governor parked while idle. They are built in as argument set 2 (`iceset=10`).
- **Wi-Fi teardown.** The kernel data abort at the end of every test run (the Wi-Fi status call after the driver had
  stopped) is gone (run wifi1, allg1).
- **Drawing speed.** The governor and the GPU frequency wake at once on the first swap, touch or key after a quiet
  period, and drags are sampled at 120 Hz (WS1): ~95-99 fps while drawing (was ~89-95). The VSync edge is read under a
  sequence lock (after elden): ~1.4 ms less from flip to latch.
- **KIT3 gains** (`icekit3=59` on the line): the TDM clock hold (above), 64 GPU address spaces instead of 32, per-thread
  CPU utilisation that follows threads across cores, the display's write-back cleaning and ordering at the latch, the
  GPU user client without default locking.
- **GPU user space** (built in iceland-gpu-userland, add-on nm2-1): the shader cache now settles after the first boot
  (no rebuild worker on later boots), elden's texture-layout fix, a fail signal for refused command buffers, and
  cross-process shared events (after UniXNU NativeMetal, MIT).
- The first publication's next-kernel lanes, now tested and installed: SIZE1 (linked firmware and big buffers in
  `__BOOTDATA`, dead dada and redwood drivers removed, built-in argument sets, the boot line toward 1023 bytes; the
  touch and GPU firmware proven loading from `__BOOTDATA`), STAB3, AUD2 (per-stream audio ownership and volume),
  PWR, SGN (off by default), ELD1. FINAL1: the hypervisor watchdog on test runs only, and an IOWatchdog for watchdogd.

### In the kernel but off by default

| Word | Why it is off |
| --- | --- |
| `icellcc_island` | the LLCC island cannot be programmed under the hypervisor (the AND view and the per-bank pages abort; refused safely, nothing written); `icedsp_holdclk` is the fix in use |
| `iceagx_rwsnoop` (KIT3 G3) | its coherence probe does not pass on this SoC, so it never acts |
| `icetouch_irq`, `icebtn_irq` | proven idle and attached; taps and key presses need an attended test |
| `icep2`, `icegl4_log` | the display waits for the swap's own GPU fence: harmless, no measured gain |
| `icecpu_floor0`, `icecpu_keyboost` (and `icegpu_uifloor` above 1000 MHz) | small fps gain for ~1-2 W while animating (owner: not on the line; install 7.3 puts the GPU floor at 1000 MHz) |
| the FT1 / FPS1 frame-time probes, `icecallout`, `icedp_census`, `icedp_i2ctest` | measurement only |

### Known issues

- **WindowServer crash at the end of a test run.** WindowServer exits with signal 11 about 0.2 s after the run's
  reset-after timer fires and the DisplayPort output stops (runs g3dsp, g3all, dpa2s). It happens only in the test
  teardown (normal use has no reset-after); open, low priority.
- The external display is tested with one dock, whose converter offers a placeholder EDID (1360x768 preferred; the
  CTA block gives 1080p60). Other sinks, higher modes and multichannel or compressed audio are untested.
- **DisplayPort audio is only partly proven** (dpa3s): continuous play, mute, unplug while playing, the second plug
  and the speaker switch are not in the log; the DisplayPort and speaker volumes moved together in the run (to be
  checked); the run's automatic `say -a` test crashed inside `say` itself (its own exception), so it gave no result.
- Install 7.3's two changes (the G-1 add-on, the 1000 MHz GPU floor) had no tablet run of their own.
- Frame pacing: frames are late on WindowServer's side (its frame is one serial chain per refresh), not the
  display's, so display-side changes (a deeper pipe, the VSync lock) do not raise the gesture test's rate (~27-29 fps
  across a whole motion).
- Not changed since 30 Nov: system sleep, the APFS volume keybag (password changes, keychain), the Photo Booth
  viewfinder fix (not on the line), Wi-Fi HT40, the light and motion sensors on the line.

### Tried and not merged

The 100 ms touch idle poll as a doze replacement (deferred), sheng's temperature-gated CPU boost (no fps gain), an
idle memory-pressure release (no power gain), the display-side pipe depth (frames are WindowServer-late), the second
P2 variant, and the Wi-Fi power-save words.

## 30 November 2026: first publication

The install-6.9 kernel (642f4b87) and the next-kernel lanes on kit2-int3 (d54d5da9, `patches/xnu-12377-next/`,
retired on 2 Dec), commit 0d9d074.
