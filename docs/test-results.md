# Test results

Every test boots the tablet from RAM or from its storage, runs unattended (or with the owner present where a person
has to look or touch), and is judged from the kernel log, the macOS unified log and the USB console. The automation
is in `scripts/auto/` and `scripts/q7/`. A case passes only if macOS comes up, the kernel log is complete, there is
no panic, no SMMU fault and no unexpected exit, and the case's own rules (`scripts/auto/rules/<case>.rules`) hold.
"Known artifacts" below are rule rows that fail for reasons outside the kernel (a word the line no longer carries,
a log line split by another print, the short schedule).

## 30 November - 2 December 2026 (install 6.10 to the install-7.2 kernel)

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
| install 7.2 | the write (owner approved, 2 Dec 09:29) | written and read back (macOS boot slot), the rest of the storage unchanged, the write protection re-armed; not yet booted from storage; no rollback image kept |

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
| Boot & kernel | Install on tablet storage (dual boot with Fedora) | Working | 95 % | install 7.2 written 2 Dec 2026 09:29 (owner approved; kernel kit2-dpa3 83ad67cd, GPU add-on nm2-1): one range at the macOS boot slot, read back equal, the rest of the storage unchanged; storage write protection re-armed; not yet booted from storage; no rollback image kept (the owner deleted the older images). Before it 7.1 and 7.0b (1-2 Dec) and 6.10 (30 Nov). Earlier: install-6.8.8 written 27 Nov 10:27 (0z341): macos-boot 01991690 = kit2-fix7 0077b846 + addon-kit2-cam2 + line 62721de3; 6.8.4 desktop proven, 6.8.8 not yet booted |
| Boot & kernel | 8 CPU cores with governor and idle | Working | 95 % | 8 of 8 cores. icesched R1 now puts WindowServer on the fast cores cpu6-7 on hardware (0z150, 0z151); d1 UI floor while drawing works (0z162). Both in kits only, not in install-6.3 |
| Boot & kernel | Boot speed | In progress | 70 % | install-6.7 (icess_ufswait=0 built in): root disk 102.7/102.9 s vs 107.0 s on 6.5 (-4.4 s); launchd 9.1/8.9 s; Finder 129.05/128.96 kernel s vs 133.3 s on 6.5 (i67t/i67u, 0z218, 0z220) |
| Boot & kernel | Safe run end (storage closed before hand-back) | Working | 95 % | The end-of-run Wi-Fi abort is gone (wifi1, allg1: "stopped cleanly", no abort); the audio DSP stop is acknowledged (g3dsp). Open: WindowServer exits with signal 11 ~0.2 s after the test-only reset-after timer stops the DisplayPort output (g3dsp, g3all, dpa2s). Earlier: Clean in every run |
| Boot & kernel | Kernel stack fix (panic after login) | Working | 100 % | Merged 82a4661a |
| Boot & kernel | Kernel memory leak after desktop | Working | 100 % | Fix (b) RamBlock kmem pages in hakios macos e72a980; zones flat on tablet |
| Boot & kernel | 4 KB-page table-size fix (sound/sensors panic) | Working | 100 % | 6a834431 in macos (merge7); audio + sensors + merge7 runs no SMMU panic |
| Boot & kernel | Kernel data-space limit raised | In progress | 50 % | Prelink fix 83f060b, unit tests pass |
| Boot & kernel | Interrupt-driven drivers instead of polling loops | Working | 85 % | iceirq (a port of piano's PianoIrq), every line routed to CPU0, shared level lines, TLMM and PMIC arbiter summaries. dsp1b: IPCC ~42-45 irq/s, DSP thread 800-870 -> 26-33 wakes/s, battery 95 -> 1.2; wifi1: PCIe iMSI, Wi-Fi pump 760-800 -> 34/s; usb1: DWC3 ~210 -> ~65 passes/s; btt1: Bluetooth 90 -> 5/s; pmt1: 7 TSENS controllers; irqa1: video interrupt and poll park. allg1: all ten built-in words attach. |
| Login & system | Background write storm after login | Working | 80 % | Stand-in list 2 built in (merge6): writes 2.5 GB to 1.3 GB per boot; top writers gone |
| Login & system | Password login to the desktop | Working | 90 % | autofix v2.2 (install-6.5): first-start auto-login kept, 0 login-window restarts, console 40 s after the wait (0z198); 6.8 regression: WindowServer abort loop (gpu-bundle-system hid the GPU plugin), removed in 6.8.1/6.8.2 |
| Login & system | Keychain and password changes | Blocked | 15 % | No password change can work: macOS checks it through the APFS volume keybag, which our Data store lacks (0z104). Login keychain opened with neither password (0z100); keychain query -25291 (0z174) / GAINS-28 B (kit2-fix8 93b40e8b): keystore answers as a Mac without a keybag (flags 0x4, lock state 0, aks_peruser); QEMU ON bar PASS; held i689t. / i689c on the tablet: 'state flags 0x4, lock state 0' seen; keychain behaviour not yet tested. / INSTALLED in 6.8.9: keystore answers as a Mac without a keybag. |
| Login & system | System Settings app | Working | 85 % | icewi_any built in (install-6.4/6.5): System Settings launches with 0 work-interval refusals (0z195) |
| Login & system | RAM and CPU use under load | In progress | 65 % | r8g CPU placement and still wallpaper installed (compressor ~48 MB in r8g); loggers off in 6.5 |
| Login & system | Low CPU use at idle | In progress | 75 % | Interrupt conversions (dsp1b, wifi1, usb1, btt1, irqa1, pmt1; built in as argument set 2): the audio DSP, battery, Wi-Fi, USB, Bluetooth and video polls, 90-870 wakes a second each, now wait on interrupts; the GPU governor parks while idle. Earlier: iceidle=2: ~0.4-0.6 W less. Idle desktop calm: load < 1, no process > 1 % CPU (0z132), ~1 flip per minute (0z145). Touch doze: the chip refuses the command (0z128) |
| Login & system | Session survives idle (no lock, no restart) | In progress | 40 % | install-6.7: display dims and sleeps at ~834 s as wanted, loginwindow is NOT restarted and apps stay open (one WindowServer pid), but the session still locks ~5 s after display sleep although the keybag answers grace 'never' (i67t/i67u 2/2, 0z218, 0z220). 6.5 restarted loginwindow; kit2 (0z275): kernel panel-dark timer armed at 10 min (iceidle_panel), wake not yet tested by hand |
| Storage | System disk read and approved Data/log writes | Working | 100 % | outside-v2 5c286e82 (skips macos-boot) unchanged in every run since S4; kit2 (0z275): WriteBooster on (wb/flush/flush-h8 0->1, 0 failed), state line G5 x2 |
| Storage | Data store that keeps your changes | Working | 100 % | Install seed install61: 61 GiB Data, Cairo, auto-login, camera pre-approved; fresh + resume proven; RAM cost < 5 MB |
| Display & GPU | macOS desktop on the panel | Working | 100 % | Owner photos + webcam, every login run |
| Display & GPU | Full GPU acceleration for all apps (Metal) | In progress | 87 % | Dock, menu bar, widgets on the GPU; WindowServer submit cost 5.4 to 0.87 ms (wcscan=2, 0z148). Known failure: Photo Booth's Core Image kernels still fail to compile for Metal (2 errors, 0z115, 0z119). Shader cache: system cache view + Shader Cache app + root priming job proven (shc1/shc2, 0z239/0z241: 5,744 pipelines in 22 min) |
| Display & GPU | System shader cache and priming (Shader Cache app) | In progress | 80 % | sc3a / sc3bq (1 Dec 2026): the cache settles at ~134 s and no ShaderCacheWorker runs on later boots (GPU add-on sc3-1 and later, nm2-1 on the install line). Earlier: Kernel view /private/var/tmp/NativeAdrenoMetal.cache shown read-only at /Library/GPUBundles (bindfs) and filled by WindowServer; /Applications/Shader Cache.app installed; root job primed 94/246 libraries (5,744 pipelines, 638 refused, 177 MB) in 22 min of shc2 (0z239, 0z241) |
| Display & GPU | Smooth motion (frames shown while moving) | In progress | 75 % | ws1 (1 Dec 2026): 94.7 / 99.0 fps while drawing (fps1a 89.1 / 95.3) with iceramp and 120 Hz drags, both on the install line; fps1a / nxb2q: the late frames are late on WindowServer's side, the gesture test's whole-motion rate stays ~27-29 fps. Earlier: r8g speed gains installed with 6.4 (icesched R1, d1 floor, m2v1 userland): 46.1/44.8 fps in r8g moves (0z173); not re-measured on the installed system |
| Display & GPU | 120 Hz panel by default | Working | 100 % | Lock at 8333.26 us = 120.00 Hz, phase error 0 us, 0 late (0z93); default since install-4 (0z94), still in install-6.3. 60 Hz pace kit gave fewer frames (0z177) |
| Display & GPU | Direct scan-out (no per-frame copy) | In progress | 85 % | 0 copied swaps in every run (0z93). Known failure: the shown buffer is handed back at its latch and redrawn while still on screen in 0.6-1 % of move frames (0z177) |
| Display & GPU | No picture glitches while moving windows | In progress | 25 % | Owner: any movement is glitchy, whole-desktop sideways jumps (0z136, 0z137). Cause seen on hardware: shown buffer redrawn while on screen (0z177). p5g hold costs 16 % fps and does not fix it (0z188) |
| Display & GPU | Retina 2x (looks like 1696x1200) | Working | 100 % | 2x built in on macos (merge7 run: 315 dpi line) |
| Display & GPU | Other resolutions (scaled modes) | Deferred | 30 % | Mode list + CPU/DPU scalers built; WindowServer never picked a scaled mode |
| Display & GPU | A840 GPU service with Turnip and speed scaling | Working | 100 % | DCVS 160-1200 MHz, UI floor 726 MHz (merge6 default) |
| Display & GPU | Still wallpaper (no Aerial video using RAM) | Working | 85 % | Still wallpaper + Aerial refused, installed with 6.4 (0z195); store set, WallpaperAgent left running |
| Display & GPU | Icon cache refresh after GPU updates | Working | 95 % | icons v2 in install-6.4/6.5: boot 1 recorded (unreadable paths skipped, not a failure), boot 2 stores kept (0z195) |
| Display & GPU | Hardware video decode (QcomIris) | In progress | 60 % | k1v (0z274): H.264 720p hardware DECODED on the tablet (exit 0 in 4 s) with the RSC drv-2 fix; the k1t panic (0z268/0z271) was the driver reading the DRV-0 RSC window. HEVC10 clip refused by avconvert (exit 205, no crash) |
| Display & GPU | Reduce Transparency (fewer blur waits) | Working | 95 % | install-6.5 (0z198): Reduce Transparency set before the session, read back [1]; second boot left alone |
| Display & GPU | External display over USB-C (DisplayPort alt mode) | Working | 80 % | dp9s2 (1 Dec 2026, owner): link trained, the controller's test pattern on the monitor. all1dp / all1dp2 (1 Dec, owner, DP-to-HDMI dock): the macOS desktop extended to the monitor at 1920x1080 60 Hz, 2.7 and 5.4 Gbit/s (HBR2) x 2 lanes, both plug orientations, re-plug and unplug; no panic, no WindowServer crash. icedp_rate_try=hbr2 on the install line since 7.0b. |
| Input | Keyboard (no Setup Assistant prompt) | Working | 100 % | Keyboard ID fix: no Keyboard Setup Assistant |
| Input | Native touchscreen (taps, drags) | Working | 90 % | Owner 'Touches working fine'; firmware now loads from the Data add-on (0z103); 2982 reads, 0 resets (0z121); the gesture player drives it (0z162) |
| Input | Power and volume keys | In progress | 80 % | icehid_power=2 built in (6.4): power key short = lock, long = dialog, set up on every boot |
| Input | Brightness control and auto-brightness | Working | 85 % | install-6.5 (0z198): macOS's corebrightnessd drives IcelandBacklight natively (told hv_vmm_present 0); 72/72 and 68/68 requests set a level in i65t/i65u, idle dim ramp works |
| Connectivity | Wi-Fi joins your network | Working | 100 % | Joins every boot of install-6.2e/6.3; the 'radio address refused' DHCP race is fixed by a retry (7d548777, 0z132, 0z134) |
| Connectivity | Wi-Fi internet for macOS apps | Working | 90 % | DHCP and SSH over Wi-Fi every boot of install-6.2e/6.3 (0z134, 0z135); 2.4 GHz upload 23 Mbit/s survives queue-full (17 Nov); 27 Nov: macOS Wi-Fi menu (sheng IO80211 route) in 6.8.7, join gaps (TKIP/WPA caps, CHANNELS_INFO) in 6.8.8: owner: Wi-Fi connected normally on the 6.8.8 kernel base (uh4 RAM boot, 27 Nov) |
| Connectivity | Wi-Fi on 5 GHz | In progress | 45 % | HT20: joins, send queue never jams, 0 firmware resets (0z114). HT40: half the frames unacked at -75 dBm (0z101). Throughput never measured; not on the installed line |
| Connectivity | SSH into macOS (key-only, over Wi-Fi) | Working | 95 % | Key login over Wi-Fi on install-6.2e and install-6.3 (0z132, 0z134); sshd key-only, passwords refused (0z135) |
| Connectivity | Bluetooth | Working | 90 % | bluetoothd On in install-6.x (0z121, 0z135); 3 BT off/on cycles keep one bluetoothd (icebt_tenc=3, 0z96), so the off crash is gone |
| Connectivity | Bluetooth classic pairing (phone, TV) | Working | 85 % | A Pixel 8 Pro and a Samsung TV paired (link key, encryption on, 'Connected') on install-6.3's kernel (0z136); classic links receive data (0z137) |
| Connectivity | BLE keyboard and mouse pairing | Working | 85 % | l7bt3 (25 Nov, 0z242): owner paired a BLE keyboard and mouse and both work; macOS shows 'Wireless Keyboard' connected, HID over BLE, no panic. The l7bt2 _Block_copy panic is fixed (libclosure signed descriptors, 2311a987) / GAINS-28 C (kit2-fix8 7d87d4a0): LE event mask 0x0086fa7f ORed in, LE 2M kept (default lemask 0x31); held i689t. / i689c on the tablet: 'lemask 49' (LE mask in), no BLE device paired in that run. / INSTALLED in 6.8.9: LE event mask 0x0086fa7f (lemask 49). |
| Connectivity | USB device mode (tablet as a USB device to the PC; console) | Working | 100 % | XNU's own driver on the tablet's DWC3 (usbcon-1, 14 Nov); iceusb=1 in every build; it carries the USB console every tablet run is read from |
| Connectivity | USB host / OTG, Type-C roles, USB-C DP out, USB HID | Working | 85 % | uh11 / uh11d (29 Nov 2026, owner present): a USB 3 stick enumerated at 5 Gbps and showed on the desktop, a keyboard at 12 Mbps; port-power floor (PORTON) alone suffices; on every install line since 6.9. Type-C display out: see the external display row (dp-out). Earlier: Root ports fixed (uh3: 2 of 2). uh4-uh6: macOS sees an attach on USB 2 but the port gets no power, even with the charger-firmware VBUS request accepted at 500 / 2000 mA. Fedora (9045ca65) hosts the same stick at USB 3 with 5079 mV on the bus. Lane USBH-D (kit2-usbh3 278e3c0b): our VBUS commands already match Fedora's; added Fedora's missing host steps behind iceusbh 0x100 (VBUS at once + bus mV), 0x200 (eUSB2 repeater tuning), 0x400 (DWC3 host bits), 0x800 (QMP USB3 PHY, never powered before). QEMU OFF bar clean. / uh7 (28 Nov, 0z371): POWER FIXED, bus 5074 mV (Fedora 5079); USB3 PHY up, repeater tuned, DWC3 bits set; the stick appears on BOTH the USB 2 and USB 3 ports but its first exchange fails (Address Device completion code 4 on USB 2, GET_DESCRIPTOR transaction error x5 on USB 3); stick no light, keyboard never seen as connected. / Code in install-6.8.9 but inert (line iceusbh=3). |
| Audio | Sound from the speakers | Working | 80 % | Speakers through the audio DSP with per-stream ownership and volume (AUD2, on the line since 6.10); the DSP stop crash fixed by icedsp_holdclk (g3dsp, g3all). DisplayPort audio: see dp-audio. Earlier: 6.8 / k1v / k2t: the sound service refused (ADSP SMMU slots taken by the video driver, 0z282); fixed in 6.8.2 (slots picked at setup, 0z286), not yet heard |
| Audio | Microphone | Working | 70 % | macOS recorded 30 s via CoreAudio (run B3): no dropouts, byte-identical WAV sent to owner; bottom mic only |
| Audio | 24 MHz timebase (sheng way) | Working | 100 % | icetb24=1 built in (macos e355b611): 24 MHz over 19.2 MHz; tablet run m8-tb24-login-1 PASS with no word on the line; fixed the recording dropouts; kit2 K5 timebase-user on the tablet (0z275): user routines changed 4, 0 traps/min, time correct |
| Audio | DisplayPort / HDMI audio output | In progress | 65 % | dpa1s: the sink offers 2-channel LPCM 48 kHz, the audio engine on and off cleanly. dpa2s (2 Dec 2026, owner, TV): PASS, a kernel tone (10 beeps) through the ADSP DISPLAY_PORT_RX_0 graph at both plugs. dpa3s (2 Dec, owner): PARTIAL, in the log: macOS's "DisplayPort" device published as the default output, two playbacks on plug 1 (3.3 s / 3.9 s, 47-48 k frames/s, 0 late, 0 lost), the volume slider drives it (-16 .. -39.75 dB), clean unpublish at HPD low, no ADSP stop / PRM release, 0 panics. icedpa=79 on the install-7.2 line. |
| Audio | Audio DSP stops cleanly (no fatal at the timed-sound stop) | Working | 95 % | g3dsp / g3all (2 Dec 2026): icedsp_holdclk holds the TDM clock across graph closes while the LLCC island is not set up (after yzddmr6 ErhaiAudio): "stop asked first ... acknowledged after 98 ms" instead of "Island SCID 12 is not configured" (the island cannot be programmed under the hypervisor: dsp1a, dsp2a). On the install line since 7.1 (icekit3=59). |
| Sensors | Ambient light sensor | In progress | 60 % | Works with the sensor words (2194 samples, 9-24 lux), but the sensor hub is left off the installed line: it refuses to share the ADSP with audio (0z96, 0z123) |
| Sensors | Motion sensors and rotation | In progress | 45 % | Accel, gyro, mag, proximity, hall read on tablet (16 Nov); left off the installed line with the light sensor (ADSP shared with audio, 0z96, 0z123) |
| Power | Battery in macOS + charging under macOS | In progress | 65 % | icebatt=6 turned charging on: +0.3-0.5 A on the PC port, +1.19 A while dark (0z96). 'Gauge never answers' was our observer bug, fixed in install-6.3's kernel, not yet read on the tablet (0z135) |
| Power | Display sleep and touch wake | In progress | 75 % | Display darks on idle (0z96) and woke on a key (0z121), but in owner boots the power key, touch and volume did not wake it (0z97, 0z102). icewake fix built into install-6.3, not yet seen (0z135) |
| Power | System sleep | In progress | 10 % | w6-sleep lane: 7 commits, icesleep1 run A3 PASS but no sleep entry seen (0z84); left out of install-5 as unproven (0z96) |
| Power | Performance and thermals | Working | 90 % | Ceiling built in: die <90 C (was 101 C); skin/board/xo thermistors armed (52 approved writes); stock shell gears from the front model; moderate pressure seen by thermalmonitord |
| Camera | Camera sensors detected | Working | 100 % | Both sensors answer |
| Camera | Camera frames (raw + colour) | Working | 100 % | Through macOS CoreMediaIO: 150 pictures in 4.1-4.3 s, JPEGs out (cam5/cam6; again in cam13-cam17, 0z105, 0z115) |
| Camera | Camera in macOS apps (FaceTime, Photo Booth) | In progress | 90 % | cam3o (30 Nov 2026, owner present): QuickTime Player live preview and recording work; Photo Booth captures, its viewfinder stays blank (Core Image refuses a texture without ShaderWrite); fix agx-cishaderwrite=1 clears every error in pbva, not on the install line; FaceTime needs an Apple ID sign-in. Earlier: Camera driver streams on the tablet (i687f + i688t on the 6.8.8 kernel, 27 Nov: ~29 fps, photo saved) after the ldr/str SMMU fix (0z330); Photo Booth still stops on the Core Image CIKL->Metal error / i689c (28 Nov, 0z373): Photo Booth CIKL FIXED: CIKL kernels and Photo Booth's fisheye.cikernel compile and render, 0 Sampler_h errors; Photo Booth's 7 distortion effects render (were blank on the old add-on), 15 of 16 effect files OK; Photo Booth stays up 45 s with no crash, camera streams under it (~28 fps). New: ~30/s CoreImage 'destination is nil' (preview target) / INSTALLED in install-6.8.9 (0z376): i689r RAM test 16 of 16 Photo Booth effect files render, Photo Booth stable. |
