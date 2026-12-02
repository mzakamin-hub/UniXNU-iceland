# Changelog

## 2 December 2026, later: install 7.3

Install 7.3 = install 7.2 with two changes, written on 2 Dec 2026 ~10:26 (owner approved; read back a294439a, the
rest of the storage unchanged, write protection re-armed), not yet booted from storage:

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
word). `configs/` carries the 7.3 line now; 7.2's line is in this repository's history.

| Install | Date | Kernel | GPU add-on | Line |
| --- | --- | --- | --- | --- |
| 7.3 (installed) | 2 Dec, ~10:26 | `kit2-dpa3` 83ad67cd (as 7.2) | g3-1 | 7.2's + `icegpu_uifloor=1000` |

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
| 7.2 (this repository's kernel; now the rollback of 7.3) | 2 Dec, 09:29 | `kit2-dpa3` 83ad67cd (+ DisplayPort audio) | nm2-1 | + `icedpa=79` |

Each install writes one range (the macOS boot slot) with the owner's approval, reads it back and re-arms the storage
write protection; the rest of the tablet's storage is checked unchanged. Install 7.2 was written and read back on
2 Dec 2026. The owner then deleted the older install images and backups (6.9 to 7.1), so the 7.2 kit's rollback
script (`scripts/install/7.2/`, to 7.1) has nothing to write back; install 7.2 itself is kept as 7.3's rollback.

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
- Install 7.3 has not been booted from storage yet, and its two changes (the G-1 add-on, the 1000 MHz GPU floor)
  have no tablet run; install 7.2 (not booted from storage either) is its rollback.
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
