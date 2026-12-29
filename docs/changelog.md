# Changelog

## install-7.33r2-sipoff (27 December 2026) — commit `b5bba991`

- **Battery Charging Safety Fix — Maker 3.3 A PD FCC Cap Restored (`hakios_iceland_battery.c`)**:
  - Removed the Wave 7.29 `OPLUS_SET_FCC = 5000000 uA` (5 A) raise and `fcc_unlocked` bypass in `charger_decide()`,
    restoring unconditional `fcc_lower(s.adapter, fcc_ma)` enforcement of the maker's `OPD2513` table
    (`hakios_iceland_charger_plan.h`: **3300 mA = 3.3 A** for PD, `2200 mA` non-PD, `1600 mA` CDP, `600 mA` SDP).
  - Updated `iceland_battmgr_prepare_sleep_fastcharge()` to cap battery FCC at `3300000 uA` (PD) / `2200000 uA`
    (non-PD) instead of `5000000 uA` / `3000000 uA`.
  - Retained 9V/3A (`27 W`) USB-PD VBUS input negotiation (`icechg_pd27w=1`) for system-load headroom while strictly
    capping battery charge current at 3.3 A.
- **Storage Flash**: rebuilt `wave733-26C91` (`b5bba991`, `W=6fa68717`), built `install-7.33r2-sipoff` (`47f25471…`),
  and flashed to `macos-boot` (`s4-slot-i807`, `outside v2 = 68fa088a`, `ro-baseline` PASS; `i806`/`i805`/`i804`/`i803`/`i802`
  intact for instant rollback; exact kernel source reconstruction verified across 6346 files).

## install-7.33-sipoff (27 December 2026) — commit `1c542d15`

- **DPU 13.0 Live `60 / 90 / 120 / 144 Hz` DFPS & 4-Layer HW Overlays (`hakios_iceland_dpu.c`, `NativeLegacyDisplay.cpp`, `HakiosIcelandBacklightUI.cpp`)**:
  factory `XN251_P_D_A0024` DSC timings for `60 / 90 / 120 / 144 Hz` exposed in macOS Displays modes, RW sysctl
  `hw.iceland.dpu_dfps_hz`, and IOKit `dpu-dfps-set`; heap-allocated 4-layer hardware overlay engine (`DMA1..DMA5`,
  `LM0..LM3` Stages 6..8, `9×32 MiB @ 0xA0000000`, overlay-only swap handling, `letterGeometry` guard, `hw.iceland.dpu_ov_enable`).
- **12 GB OPD2514 High-RAM Maximization (+401.1 MiB) + `ICELAND_VM16K` Foundation (`arm_vm_init.c`, `machine_routines.c`, `pmap_data.h`, `pmap.c`, `vm_shared_region*.c`)**:
  raised outside RAM run capacity `16 → 24`, added 3 verified 12 GB high-RAM banks (`+401.1 MiB`, all 7 `iceram_more`
  runs = `826 MiB` hardware-verified at boot, lifting usable macOS RAM to `11.03 GiB`), and ported `iceland-vm16k.patch`
  behind `#if defined(ICELAND_VM16K) && ICELAND_VM16K`.
- **Prime `4.608 GHz` Turbo, `MTCompactV7` Pogo Gestures & `IOPMPowerSource` Telemetry (`hakios_iceland_cpu.c`, `hakios_iceland_gpu.c`, `IcelandHidProbe.cpp`, `RedwoodBattery.cpp`, `tools/padctl`)**:
  perf-mode-gated `4.608 GHz` Prime boost (`hw.iceland.cpu_turbo_hits`), wired `iceland_mtp_active/feed` to `gMtp`
  `MTCompactV7` for Pogo Cover trackpad gestures, exported 25 CPU/GPU/SuperVOOC/PerfMode telemetry keys on
  `IOPMPowerSource` (`RedwoodBattery`), and added `tools/padctl`.
- **Verification & Storage Flash**: verified 100% DPU zero-copy (`690/690` frames, `986/986` relbuf
  dispatches), live DFPS `120→144→90→120 Hz`, `hw.memsize=11,846,156,288` (`11.03 GiB`), `107` Prime turbo hits, 5-pipe
  4-layer overlay engine ready (`rdy=1 en=1 act=0`), `0` panics/SMMU/PAC faults; flashed to `macos-boot` (`s4-slot-i806`, `0e5aaa69…`,
  `outside v2 = 68fa088a`, `ro-baseline` PASS; exact kernel source reconstruction verified across 6346 files).

## install-7.32-sipoff (27 December 2026) — commit `f1178d94`

- **Full `UniXNU/UniXNU-iceland` (`38dd211`) Parity**: P-cluster `avoid_processor` scheduler migration (`sched_clutch.c`),
  5 s shutdown swapfile cap (`kern_shutdown.c`) + WDT beat (`IOPMrootDomain.cpp`), full Pogo cover keyboard/trackpad wake
  + Hall lid `GPIO98` clamshell (`IcelandPogoKeyboard.cpp`, `IcelandSleep.cpp`), Dual-SC8547D SuperVOOC 2.0 (untested on wall chargers; add `svooc=0` to disable) +
  WCD939x USBSS mux + dark-charge standby (`IcelandSuperVooc.cpp`, `GeniI2c.c`, `kern.icesvooc`), and 4-tier `perf-mode`
  (`0..3`) + `thermal-unlock` (`hw.iceland.perf_mode`, `hw.iceland.thermal_unlock`). Flashed to `s4-slot-i805` (`71d1a832…`).

## install-7.31-sipoff (27 December 2026) — commit `6fd303c3`

- **Closed-Loop SpeakerBoost 7.0 + `INSTALLCAND-731` (`NMAdrenoMetal` + `CoreFP`/`MusicBridge`)**: fixed OPD2513 6-amp
  `acdb` (`74/78`) TDM_SRC `ctrl_data_out_enable=1 + delay=1` for `iceamp_sboost=2` (`hakios_iceland_adsp.c`); bundled
  `NMAdrenoMetal` (`5b5e2af2`: RT, SIMD8x8, BinaryArchive, OpenCL/GL) + `unixnu-corefp-helper` +
  `libunixnu_music_bridge.dylib` in `INSTALLCAND-731` (`8bceef63…` / trustcache `7170d2c6…`). Flashed to `s4-slot-i804`
  (`34bd04c2…`).

## install-7.30-sipoff (27 December 2026) — commit `893260fb`

- **Display, Touch, BT, DP-Out & Audio Foundations**: `NT36536` Double-Tap to Wake (`icetouch_d2w=1`), SM8850P DPU 13.0
  DSPP hardware PCC (`icedpu_pcc=0` default, live `kern.icedpu_pcc`), DPU cursor latch wait (`#824`), BLE flush buffer
  (`#12`), USB-C empty-sleep wake fix, `DPO` 4-lane recovery (`#6`) + `2560×1440` HiDPI + skip redundant EDID (`#819`),
  SuperVOOC & SpeakerBoost foundations, `qcomiris-w730.o`. Flashed to `s4-slot-i803` (`9627637a…`).

## install-7.29r2-sipoff (27 December 2026) — commit `ad964258` + `INSTALLCAND-729`

- **Embedded Wave 7.29 Userland Tweaks in `gpu.addon` (`INSTALLCAND-729`, `6ea43082…`, `84` members)**: added
  `daemons/org.iceland.w729tweaks.plist` (runs automatically on boot via `gpu-addon-daemons=1`, alongside existing
  `daemons/org.unixnu.securetoken-disable.plist`; escape hatch `icew729tweaks=0`) to apply the AirPlay 4:2:0 mirroring
  fix (`senderSupports4k60444 = false` system-wide and per-user), install `/usr/local/bin/iceland-charge-limit`, and arm
  a 45 s `UserAccountUpdater` login-hang guard with zero manual macOS setup.
- **Verification & Storage Flash**: RAM-boot `w729b` passed 43/43 automated rules (`AIRPLAY_SYS_444=0`,
  `AIRPLAY_USER_444=0`, `CHARGE_HELPER_OK=1`, `W729TWEAKS_PLIST_OK=1`, `0` panics/SMMU/PAC faults); flashed to
  `macos-boot` (`s4-slot-i802`, `961764e3…`, `outside v2 = 68fa088a`, `ro-baseline` PASS).

## install-7.29-sipoff (26 December 2026) — commit `ad964258`

- **6-Speaker TFA9866 Bias & Bass-Forward DSP (`hakios_iceland_adsp.c`)**: per-amp hardware attenuation
  (`iceamp_bias=1`: 4× woofers `0.0 dB`, 2× tweeters `-7.0 dB`) and live-switchable `icesnd_tone=2` 5-stage bass DSP
  (`kern.icesnd_tone=0|1|2`, cap-guarded).
- **USB-PD 9V/27W + 5A FCC & Bypass Charge Limit (`hakios_iceland_battery.c`, `hakios_iceland_charger_plan.h`)**:
  9V/27W PD input negotiation (`icechg_pd27w=1`; temporary 5A FCC raise removed in `install-7.33r2-sipoff` in favor of maker's 3.3 A cap) and `kern.unixnu_charge_limit` (`0` or `50..95`% with 5%
  hysteresis).
- **Prelink Expansion (`105` kexts, `0` unresolved)**: added `AppleUSBAudio`, USB-C CDC NCM/ECM, ASIX/Realtek USB
  Ethernet, and `IOGameControllerFamily` + `AppleGameControllerPersonality`.
- **UI, Buttons & Shutdown Polish**: rotation-aware volume keys (`icebtn_rotvol=1`) and screen-on 3 s Power clean
  shutdown (`icebtn_pwroff=1`) in `hakios_iceland_buttons.c`; visible slider-bottom backlight floor (`icebl_floor=80`)
  in `HakiosIcelandBacklightUI.cpp`; bounded `IOPMrootDomain` shutdown `waitQuiet(3 s)`.
- **BT & Video Reliability**: WCN7860 post-sleep crash-dump auto-recovery + static BSS `chunk[256]` in
  `hakios_iceland_bt.c`; rebuilt `qcomiris-w729.o` (`54d2f904`) with `QcomIris` PR `#4` and PR `#6` (12/12 ASan+UBSan
  host suites PASS).
- **Verification & Storage Flash**: RAM-boot `w729a` passed 39/39 automated rules (`0` panics, `0` SMMU/PAC faults, `0`
  audio cap breaches, all 6 TFA9866 amps verified, 100% DPU zero-copy); flashed to `macos-boot` (`s4-slot-i801`,
  `6882d214…`, `outside v2 = 68fa088a`, `ro-baseline` PASS; exact kernel source reconstruction verified across 6333
  files).

## install-7.28-sipoff (26 December 2026) — commit `f41017d7`

- **Continuity BLE RPA Synthesis & 16-Slot Ext-Adv (`QcaBluetooth #8`)**: ported freestanding `hakios_iceland_bt_rpa.h`
  into `hakios_iceland_bt.c` (`icebt_rpa_adv=1` default, zero `__DATA` growth) for `ah(Local_IRK, prand)` RPA upgrade
  on Continuity/AirDrop LE advertising sets.
- **DP 1.3+ Extended Receiver Caps `0x02200` (`UniXNU-sheng #316`)**: parsed and validated Extended DPCD `0x02200` in
  `hakios_iceland_dp.c` when `DPCD 0x00e[7]` is set, enabling HBR3 4K60 on USB-C docks that advertise HBR3 only in
  extended caps.
- **CS Validation Bitmap Fixup Protection (`OPPO-Pad-Mini #107`)**: skipped `CS_BITMAP_SET` and rejected
  `CS_BITMAP_CHECK` on `cs_text_fixup` / user timebase pages (`ubc_subr.c`, `machine_routines.c`, `vm_protos.h`,
  `vm_fault.c`).
- **`MiniAppleKeyStore` macOS 27.3 Selectors (`AppleKeyStoreState #12`)**: handled selectors `57`, `88`, `94`, `105`,
  and `107` in `MiniAppleKeyStore.cpp`.
- **Video & AuthStore**: rebuilt `qcomiris-w728.o` (`46962ccd`, `QcomIris` `#3` NOSHOW frame recycling + `#5` encoder
  `420f` full-range color) and composed `INSTALLCAND-728` (`AppleAuthStore` PRs `#6`–`#10` `6721554e`, 6/6 CI ASan+UBSan
  tests PASS).
- **Verification & Storage Flash**: RAM-boot `w728a` passed 37/37 rules + full 420 s USB console (`0` panics, `0` PAC
  faults, `0` data aborts, `0` RDDMs, `0` SMMU faults); flashed to `macos-boot` (`s4-slot-i800`, `e2700ed9…`,
  `outside v2 = 68fa088a`, `ro-baseline` PASS; exact kernel source reconstruction verified across 6333 files).

## install-7.27r2-sipoff (25 December 2026) — commit `689ad12b`

- **macOS 27.3.1 (`26C91`) Display Zero-Copy & Color Fix**: updated `pe_builtin_args.c` `text-fixup0` to `26C91`
  `QuartzCore` offset `0x5e8a68c` (`08060037 -> 1f2003d5`) and defaulted `NativeLegacyDisplay.cpp` `fb-half` to `2`
  (`kEncoded`), restoring 100% DPU zero-copy `'BGRA'` (`0` CPU copies, `WindowServer` CPU `<1%`) and accurate sRGB
  gamma.
- **AWDL / AirDrop Live Activation & Hardening**: preserved `IFEF_AWDL` (`0x003e0000`) on `awdl0` in `dlil.c` /
  `kpi_interface.c`, aligned `NativeNullEthernet.cpp` `awdl0` MAC derivation with `Ath12kWifi`, fixed arm64e PAC IA
  discriminator mismatch on `struct nw_wifi_awdl_events` (`__ptrauth(ptrauth_key_function_pointer, 0, 0)` in `nw_abi.h`),
  and rebuilt `ath12k-w727.o` (`878bce6d`) with a 20 s unassociated-idle debounce before `awdl-only` monitor vdev,
  synchronous STA scan/vdev monitor preemption, and a NULL `ar` guard in `ath12k_mac_op_hw_scan()` abort cleanup.
- **System & Boot-Line Gains (`887 B`, 63 words)**: raised `ice_vnodes` default to `78848` (`unix_startup.c`); dropped
  `vm_compressor=2` (restoring ADT `vm_compressor=4`) and `icetouch_doze=3`; added explicit `iceappleid=1` (keeping
  `adid` and `amsaccountsd` enabled), `iceiris_enc=1`, `icewifi_scanask=1`, `icewifi_live=1`, and `icecpu_boostend=1`.
- **Verification & Storage Flash**: RAM-boot `w727f` passed 36/36 rules + full 420 s USB console (`0` panics, `0` PAC
  faults, `0` RDDMs); flashed to `macos-boot` (`s4-slot-i799`, `a6571f77...`, `outside v2 = 68fa088a`, `ro-baseline`
  PASS; exact kernel source reconstruction verified across 6332 files).

## install-7.27-sipoff (25 December 2026) — commit `38f67783` (macOS 27.3.1 / `26C91`, flashed to `macos-boot`)

- **RAM-boot verified 20/20 rules PASS (`w727c`) and flashed (`s4-slot-i798`, `ro-baseline` PASS)**: zero panics, zero
  SMMU/PAC/IRQ-storm faults, zero `.ips` crash reports; `PRODUCT_VERSION=27.3.1`, `BUILD_VERSION=26C91`, `OSRELEASE=26.3.0`,
  `FizzC26C91.arm64eSystemCryptex` mounted over existing persistent `Data`.
- **macOS 27.3.1 (`26C91`) Kernel & Prelink Rebase (`b80a0e00`..`38f67783`)**: regenerated all 632/632 Native ABI
  bindings against `26C91` `kernelcache.release.mac17j`, applied `darwin26-launch-constraint-kpi` for `26C91` AMFI
  (`launch_constraint_data_get_{is_exec,caller_is_platform_binary,caller_is_xpc_launcher}`), updated `XnuPrelink`
  (`fileset-26C91-symbols.json`) and `sb-rebind-26C91.py` (`0` unresolved refs, `0 B` `__DATA` growth), and updated
  `XNU_OWNER_{ROOT,CACHE,APP}_VOLUME_UUID` + ADT (`adt-variant-727.toml`) to `26C91` volume UUIDs.
- **Zero-Risk A/B Slot-B Staging (`iceos_slot=2`)**: staged `26C91` `OS`, `SystemOS`, `AppOS`, and gen-2 `VerifiedRoot`
  hash tables into reserved `os-b` + `systemos-b` (full UFS SHA-256 readback PASS), keeping Slot A (`26C5035r`) and
  `install-7.26-sipoff` (`i797`) intact for instant rollback.
- **26C91 Bluetooth & Add-on (`INSTALLCAND-727`)**: patched `26C91` `bluetoothd` (64/64 verified addresses) + built
  `arm64e` `QcaBTType0.dylib` and 4-module `26C91` trustcache (`18,828` hashes); live-verified `/dev/cu.BLTH` probe,
  `en0` (`lqm 100`, `0%` ping loss), `awdl0` + `wifip2pd`, `NMAdrenoMetal` (`20/20` swaps, `120 Hz`), and `Google Chrome`.

## install-7.26-sipoff (25 December 2026) — commit `b4997773` (flashed to `macos-boot`)

- **RAM-boot verified 100% PASS (`w726a`, `w726f`) and flashed (`s4-slot-i797`, `ro-baseline` PASS)**: zero panics,
  zero SMMU/PAC/IRQ-storm faults; `539/539` display swaps accepted, `icewifi_lqm: link quality 100`, `AGX-GL-PROBE: PASS (fails=0)`.
- **Chrome / Claude / Electron Fix (`RC_DARWIN_KERNEL_VERSION=26.3.0`)**: switched kernel `osrelease` from 5-digit
  `12377.121.6` to `26.3.0` so Chromium's `MacOSMajorVersion()` (`len <= 4` check) succeeds (`Google Chrome 159.0.8154.113`
  and `Claude 19.56994.1` verified live in `w726a` and `w726f`).
- **AWDL / AirDrop (`icewifi_awdl=1`, `ath12k-w726.o` + `IcelandWifiAwdl.cpp`)**: ported `UniXNU/Ath12kWifi` AWDL
  engine (`main` + PRs `#25`/`#26`) with Peach/WCN7880 (`ATH12K_HW_QCC2072_HW10`) RX-descriptor adaptation and
  `UniXNU-sheng` `awdl0` virtual interface + IOUC event pipe + BT ch6 coex (`1,913` Ath12kWifi + `1,657` sheng host
  assertions PASS). Deferred `NativeNullAwdl` spawn until after `en0` is named guarantees zero `IONetworkStack` unit-0
  collision (`awdl0` UP with `fe80::`, `IFEF_AWDL`, `wifip2pd` bound, `en0` 0% ping loss in `w726f`).
- **Background Daemon & Power Tuning (`kern_exec.c`, `ctxoff=0`, real idle sleep)**: auto-allows `amsengagementd` under
  `iceappleid=1` (`amsaccountsd` `100% -> 0%` CPU), auto-allows `wifip2pd` under `icewifi_awdl=1`, lifts `contextstored`
  under `ctxoff=0` (`dasd` `coreduet:context 4099` errors `~15,000 -> 0`), and drops `iceidle_lock=0` (`PreventSystemSleep = 0`).

## install-7.25-sipoff (25 December 2026) — commit `d6a0cbe6` (flashed to `macos-boot`)

- **RAM-boot verified (`w725a`, `w725c`) and flashed (`s4-slot-i796`, `ro-baseline` PASS)**: zero panics, zero SMMU/PAC/IRQ-storm
  faults, zero WindowServer crashes; `320/320` swaps accepted, `AGX-GL-PROBE: PASS (fails=0)`, `icewifi_lqm: link quality 100`.
- **NativeMetal A840 (`0214`, `UniXNU/NativeMetal` PR `#108`, CI `51767465662`)**: virtual 32-lane compute SIMD-groups
  (`threadExecutionWidth == 32`, preserving hardware wave barrier cap) for Apple MPS / CoreML; all 24 CI steps green.
- **Iris VPU 4.0 (`qcomiris-w725.o`) & WCN7860 Wi-Fi (`ath12k-w725.o`)**: interlaced H.264 SW fallback (`OPPO-Pad-Mini` `#147`),
  macroblock picture-size session budgeting (`OPPO-Pad-Mini` `#148`), and buffered group RX peer recovery after DTIM (`Ath12kWifi` `#27`).
- **Factory Display Calibration (`INSTALLCAND-725`)**: read-only OnePlus Pad 4 (`XN251`) ColorOS QDCM → macOS ICC v2.4 profiles
  (`OnePlus-Pad-4-XN251-ColorOS.icc` and `OnePlus-Pad-4-XN251-Warm.icc`) installed automatically to `/Library/ColorSync/Profiles/Displays/`.
- **Opt-in Magnetic Pogo Keyboard & Boot-Args Headroom (`17d128d0`, `d6a0cbe6`)**: added opt-in magnetic Pogo keyboard &
  trackpad (`pogo-kbd=4`, `takasugl` via `UniXNU/UniXNU-iceland` `#2`, 0 `__DATA` growth, inert when omitted) and promoted 9 proven 7.24 defaults into
  `PE_builtin_boot_args` (shrinking tablet boot line from `952 B` to `819 B`).
- **Apple ID userspace guard (`configs/install-7.25-sipoff-kernel-args.toml`)**: kept literal `iceappleid=1` on the
  production boot-args template (`832 B`, `59` words, `120 B` free) so userspace LaunchDaemons (`org.iceland.sysquiet.plist`
  and `org.iceland.guiquiet.plist`, which inspect `sysctl -n kern.bootargs` for `com.apple.adid` and `com.apple.amsaccountsd`)
  always keep Apple ID / App Store daemons enabled; live macOS 27.3 Apple ID 2FA sign-in verified.

## install-7.24-sipoff (25 December 2026) — commit `38a11e2f` (flashed to `macos-boot`)

- **RAM-boot verified 100% PASS (`w724a`, `w724b`) and flashed (`s4-slot-i795`, `ro-baseline` PASS)**: zero panics,
  zero new crashes, zero SMMU/PAC/IRQ-storm faults; `AGX-GL-PROBE: PASS (fails=0)` across both `type=0x20`
  (`IOGPUSurfaceMTL`) and `type=0x0` (GL Broker).
- **Touch (`22171146`, `38a11e2f`)**: fixed GENI SPI TX FIFO overflow via `GSE_TX_FIFO_STAT`, lowered download clock to
  8 MHz (`218 ms`, 28x speedup, 2/2 consecutive PASS) with automatic fallback to GPIO bit-bang SPI, and added
  `icetouch_coal=8` (`UniXNU` PR `#441` TouchCoalesce deadband).
- **Platform, Power & Scheduler (`4efe9f91..7058b30f`)**: `/options` kept as live `IODTNVRAM` (`OPPO-Pad-Mini` `#150`),
  `sched-daemon-ecore=1` (`UniXNU` `#442`), `IOServicePM` queue `kActive` (`UniXNU` `#438`), `com.apple.lskdd` disabled
  (`UniXNU-fuxi` `#73`), and `RedwoodBattery` 100%-idle `poweradapter` dedup (`UniXNU-fuxi` `#76`).
- **Sensors & Userland (`icesns=1`, `INSTALLCAND-724`)**: enabled ADSP QSH accel + lux streaming alongside audio over
  the lock-free FastRPC RX ring (3,825 accel + 1,553 lux live samples), added SIP-safe
  `org.unixnu.securetoken-disable.plist` (`UniXNU` `68ce043a`), and added `platform-sleep=1` to the boot line (note: real system sleep was not exercised in that run and panics when left idle; keep `platform-sleep` off until the sleep fix is installed).

## install-7.23-sipoff (25 December 2026) — commit `f816b83e` (flashed to `macos-boot`)

- **RAM-boot verified (`trka`, `trkb`, `trkb5`, `trkabc`) and flashed (`s4-slot-i794`, `ro-baseline` PASS)**: zero
  panics, zero new crashes, zero SMMU/PAC/IRQ-storm faults, zero `verify_swap failed` across all 4 RAM boots.
- **Track A (`2a728d33..6cca6c8f`)**: `vm_fault` CS bitmap fixup, `SoftwareAES` ECB/CTR + nullable IV + extra
  FairPlay UID0 selectors (`aes_registered=1`, `fairplay_0x899_uses=2`), GICv3 runaway IRQ storm guard, GPU IFPC-off
  before reset/SMMU switch, Broadcom `0xFCE9` IRK -> WCN7860 LE Resolving List, and ADT `/defaults`
  `insecure_hpr=1` + `fp-identity-scrambler-version=2` (`fpdi_42651_count=0`).
- **Track B (`0142239a..f816b83e`)**: DPU 13.0 UBWC 6.0 (`icedpu_ubwc=1`, `static=0x103e`, 0 errors), lock-free
  16-slot FastRPC RX ring (`icefrpc_ring=1`, `0-1 ms` sensors PD attach, `22b ATTACH PASS`), dark-unplugged SOCCP
  battery throttle (`icebatt_slppoll=30000`), and AGX OpenGL surface (`0x20`) + GL Broker (`0x0`) (`iceagx_gl=1`,
  live-verified `IOSurface` create/lock/unlock/port-mint/release on SM8850P). `icetouch_geni=1` (QUP4 SE0 GENI SPI)
  is included opt-in and kept OFF by default on `install-7.23-sipoff` after a 1-in-3 boot `reset state 0` failure at
  12 MHz.
- **Track C (`INSTALLCAND-723`, 74 members)**: `NMAdrenoMetal.bundle` updated with PR #122 patch `0213` (live-verified
  across WindowServer, Finder, System Settings, WallpaperAgent, VTDecoderXPCService; `254/254` swaps), plus
  `BaldurMetalGL.bundle`, `OPDTune.app`, and `baldur-osk` (live-verified under AMFI + AGX).

## install-7.22-sipoff (24 December 2026) — commit `dc465e7e` (`op2f` verified)

- **Native Apple ID / KeyStore / `en0` / `persona` stack (`99adaf2d..dc465e7e`)**: `SoftwareAES` `0x89c`/`0x89d` keys,
  `MiniAppleKeyStore` KeyStoreStandIn, `en0` `IOPrimaryInterface` aligned with `/chosen/mac-address-wifi0`, audit-token
  `persona` info, `iceappleid=1` launchd daemon lift, and `hvg_sysctl` returning `hv_vmm_present=1` only to
  `WindowServer` under `iceappleid=1` so `NativeLegacyDisplay` accepts 100% of swaps with `/defaults/vmm-present=0`.
- Verified in 20-minute RAM boot `op2f`: `akd` Anisette succeeded, `AppleIDSettings` HTTP 200 (past 403 Unsupported
  Device), 100% display swaps accepted.

## kernel-c6-721 (24 December 2026) — commit `97e42576` (RAM-boot verified: `c6perf`, `c721a`, `c721b`)

- **RAM-boot verdict (`GO`)**: zero panics, faults, alarms, or underruns across `c6perf`, `c721a`, and `c721b`;
  picture `17.85 s`, Finder `19.80 s` (sub-20 s). (`install-7.20-sipoff` remains on storage while the
  `install-7.21-sipoff` kit awaits owner write approval.)
- **Memory (`iceram_more=1`)**: `hw.memsize=11433934848` (`+425.4 MiB` live reclaimed outside RAM runs);
  `3604 MB` 4K free RAM at 480 s.
- **Display & video**: `icevrr=60` built in (`0` underruns, `0` FIFO errors), `icedpo_direct=1` built in,
  `icevideo=1` verified at stage 6 (line-controlled).
- **Platform & power built-ins (`97e42576`)**: `icecpu_gearoff=4`, `icecpu_ceil=2`, `icebatt_weak=1`,
  `icebatt_halt=1`, `icebatt_haltthr=1`, `icecsync_addr=1`; `iceusbh_t8=1` verified on line (kept off in built-in
  defaults). `iceufs_late=1`, `icemic_od=1`, and `icesnd_tone=1` preserved.
- **Safe fallbacks**: `icepanel_hz=144` and `icewifi_sae=2` are built in and fall back safely until the
  display-clock and SAE driver hooks are wired (`SSV=p123sd2`, `LXV=w5g` / `ath12k-w5g`).
- **Source delta**: 94 commits (`65d9e954..97e42576`), 25 modified files, 0 added, 0 deleted.

## install-7.20-sipoff (23 December 2026) — kernel `65d9e954` (`kernel-c5-d1-micfix`)

- **Audio capture (`P123-96`)**: `bsd/dev/hakios_iceland_adsp.c` dispatches `DATA_RSP_RD_DONE_V2` on payload length
  so SM8750/SM8850 56-byte SPF V2 responses (no offset field) decode timestamp, flags, and frames accurately while
  preserving 60-byte ABI support. Boot line drops `icemic_od=0` so built-in `icemic_od=1` is active.
- **Audio robustness (`P123-95`, `P123-97`)**: quieter logging on normal audio, DSP-crash restart guard, limiter
  bypass with `kern.icesnd_tone=0`.
- **Storage (`P123-90-D1`)**: `iceufs_late=1` built in (5 s first-command wait and READ CAPACITY(16) retries),
  `iceufs_trimskip=30` on the boot line.
- **Display (`P123-64`)**: `icevrr` checks DSI hosts and restores 120 Hz cleanly at run end.
- **Diagnostics**: `osfmk/arm64/hakios_icegap.c` read-only frame-gap census (default off, test word `icegap=1`).
- **Config & add-on**: `configs/install-7.20-sipoff-kernel-args.toml` (63 words, 904 B, private hash `96feb8d0`),
  `configs/gpu-addon.pins` updated to `INSTALLCAND-720b` (`gpu.addon` `c4ff8a37`, `trustcache.bin` `65b56563`).

## 16 December 2026: install 7.16r5e

The published kernel moves from install 7.6k's (`kern-4` f0c52b1b) to install 7.16r5e's (`inst17r5e` 0bb87668): 272
commits on top of f0c52b1b. `patches/xnu-12377/` and `drivers/xnu/` are regenerated from it against the same base
(xnu-12377.121.6 + dada 85896d8; the reconstruction from base + drivers + series is checked identical to the source
tree). `drivers/storage/` is unchanged (the same `stor-1` sources; the storage archive was rebuilt from them).
`configs/` carries the 7.16r5e line, ADT variant and GPU add-on pins; `scripts/install/7.16r5e/` is the kit that built,
copied and wrote it. The earlier kits stay as published.

Install 7.16r5e was written on 16 Dec 2026 with the owner's approval: one range at the macOS boot slot, read back equal
(macos-boot image 7b4110b4), the write protection re-armed. It replaced install 7.16r3c-sipoff (87f48046). Install 7.15
(f9a73a60) is kept as the rollback (`scripts/install/7.16r5e/s4-slot-i784back-local.sh`, with its own owner word).

| Install | Date | What it adds to the kernel |
| --- | --- | --- |
| 7.7 | 8 Dec | the DisplayPort steps (HBR3, wider than 2560, USB 3 beside DP, DDR vote), the docks that follow a powered dock, WIFI9 (block-ack, ring sizes, checksums by the radio) |
| 7.8 to 7.14 | 8 - 14 Dec | the NativeMetal-only WindowServer route default, the DISP3 display kits (Mirror, double buffered DP-out), GAIN8 to GAIN10 and PERF11 / EN11 to EN14 (timed present, Wi-Fi M1 retransmit, GPU hang recovery, thermal trips from the device tree, CPU framing), the S10G and S12 lanes (display, touch, idle, clean-up) |
| 7.15 | 15 Dec | S12 to S15 (touch SPI, hardware cursor, MC0 DDR floor on underruns, segment walk, GPU recovery), the `INST16` defaults |
| 7.16 to 7.16r3c | 15 - 16 Dec | the S16 kits (GPU recovery by warm reset, late-frame kit, error and loop clean-up, launch-daemon lists), SIP file-system word `icecsr_fs` (owner gate) |
| 7.16r4 | 16 Dec | `icedpo_lazyreg` off, the Wi-Fi country log |
| 7.16r5 to 7.16r5e | 16 Dec | docks that do not power the tablet (`icebatt_otgfast`, `iceusb_ucsiev`, `icedpo_nomode`), Wi-Fi regulatory power / HT SM power save / VHT capability readers, receive batching 64 on the queue and flush path, the SysCfg service, the battery bank child, the camera PLL reset and anti-banding exposure, deeper sleep (off), the pen (off) |
| **7.16r5e** (installed) | 16 Dec | `inst17r5e` 0bb87668 + the add-on `allk-25r5` + the 938-byte line |

### What changed since install 7.6k

- **DisplayPort out**: HBR3 (`icedp_hbr3`), outputs wider than 2560 with a layer-mixer pair (`icedpo_4k`), USB 3 beside a
  2-lane DisplayPort (`iceusbh_ss_dp`), Mirror (scaled and letterboxed swaps), a double-buffered output latched at INTF_0's
  vblank with write-combined buffers and a bandwidth vote that counts the DP head (`icedpo_dbuf`, `icedpo_wc`,
  `icedpo_vsync`, `icedpo_bw`), one plug and publish per link generation (`icedpo_once`), the copy waiting for the GPU
  fence (`icedpo_fence`), recovery from a flip that never latches (`icedpo_recover`), a quiet link (`icedpo_quiet`).
  Docks that do not power the tablet: `icebatt_otgfast` (VBUS at once for an unpowered sink partner, never when a fresh
  UCSI status shows a contract the tablet sinks from), `iceusb_ucsiev` (a new UCSI connector status reaches the USB thread
  and the VBUS rule at once), `icedpo_nomode` (an unplugged output publishes no usable mode).
- **Wi-Fi**: 802.11ax and 802.11be (`icewifi_he`, `icewifi_eht`), TWT (`icewifi_twt`), recovery from a WMI hang
  (`icewifi_wmiwd`), block-ack requests answered and windows up to 256 (`icewifi_ba`, `icewifi_ba256`), the transmit
  queue of 512 and the receive ring of 1024 (`icewifi_txlen`, `icewifi_rxring`), TCP / UDP checksums by the radio
  (`icewifi_csum`), the M1 retransmit reader (`icewifi_m1rt`), link quality that follows the authorized link, the first
  scan of a wake or boot auto-join on the join channels (`icewifi_fj`), a 1536-byte access-point information-element record
  (`icewifi_ie`), the regulatory power from the firmware's own domain (`icewifi_regpwr`), the HT SM power save and
  VHT capability readers (`icewifi_smps`, `icewifi_vhtcap`), and receive batching: each frame is queued on the input queue
  and flushed once per driver pass, 64 frames by default (`icewifi_rxbatch`; `=0` is the old path).
- **GPU**: GX dependency votes, a fence-deadline boost (`icegpu_fboost`), DCVS level 8 and wake, idle slumber with a DDR
  floor behind a measured word, hang recovery that keeps a hang to its address space and skips only the hung job
  (`icegpu_restart=3 / 4`), recovery by warm reset first, the fence wait ending at the GPU completion interrupt
  (`iceagx_irqdone`), the scoped-import submit and status page, the manifest methods, the A840's context-switch registers
  behind a test word (`iceagx_preempt`), a bandwidth tier (`icegpu_bwtop`) and bounded clean batches (`iceagx_cbatch`).
- **CPU and scheduling**: the DDR vote that follows the CPUs, boot-time boost, the thermal trips of the device tree (90 /
  105 / 112 C and the 114 C alert), the governor kick on touch, frame-time capped framing (`icecpu_framecap`), per-CPU idle
  statistics, interrupt spreading (`iceirq_spread`), the window server's real-time wakes on an idle prime core
  (`icesched_ws`), the macOS Low Power Mode honoured (`icepm_lpm`), the timer-slop counters (`kern.icetmr`).
- **Display**: a timed present (`icetp`), the panel's hardware cursor plane (`icedisp_hwcur`), the vblank interrupt masked
  while the display is off, a refresh-lock and wake fix, the idle vblank tick that stops 100 ms after the last swap
  (`icedisp_vbidle`, off by default), the display's DDR floor raised only while underruns grow.
- **Camera**: the sensor PLLs back into reset before a re-start (`icecam_pllreset`) and anti-banding exposure
  (`icecam_band`).
- **Input**: an Apple multitouch trackpad beside the digitizer (`icetouch_mtp`), touch noise isolation at the report level
  (`icetouch_noise`), doze retries (`icetouch_doze`), a stale-interrupt drain, and the NT36536 stylus as a HID pen
  (`icepen`, off by default).
- **Storage**: `iceufs_q31` (31 queued tags, the sync a flush barrier), `iceufs_qos`, a UFS host reset with requeue
  (`iceufs_reset`), the paired boot volume group for Spotlight and the Apps grid (`icevolgrp`), `/Library/Apple` as a real
  directory on Data (`iceaplib`).
- **System**: a read-only SysCfg service (`icesyscfg`: Safari's per-page MobileGestalt wait of 5 s is gone), the battery
  pack and bank children, the audio engine period (`iceaud_lat`) and its self-healing (`iceaud_heal`), the Darwin 26
  system call counters, `fcntl` close-on-fork and `pipe2` behind words, the compressor's free reserve, the `host_statistics64`
  count, stand-ins and shorter launch-daemon lists (`launchd-disable=3`, the CommCenter and msrpc lists), the
  Mac identity in the device tree (`iceid_mock`), `icecsr_fs` (the system volume's protection relaxed; owner gate, code
  default off, set on the 7.16r5e line), and a log-only idle and sleep survey.
- **Clean-up**: `icelid` removed, a set of words defaulting to off, the DEVELOPMENT configuration trimmed
  (`MASTER.arm64.iceland`).

### In the kernel but off by default (or off on the line), since 7.6k

| Word | Why it is off |
| --- | --- |
| `icedisp_vbidle` | the idle vblank tick stops after 100 ms: code default off after the 16 Dec RAM results |
| `icesleep_deep` (`icesleep_deep_depth` 1 core, 2 cluster, 3 system) | deeper sleep behind one master word: off after the 16 Dec RAM results |
| `icepen`, `icepen_palm` | the stylus: no pen to test with, a self-test and finger regression only |
| `icegpu_wakend` | the GPU wake boost never doubled: off after the 16 Dec RAM results |
| `icegpu_wakelow`, `icedpo_lazyreg`, `icegpu_cxvote`, `icecpu_boostend`, `icekeystore_grant`, `locstand`, `icegpu_recover` | code default 0 (owner gates or opt-in until a device proof) |
| `icecsr_fs` | owner gate: the kernel leaves the system volume protection on unless the line says `icecsr_fs=1` |
| `iceagx_preempt`, `icestall`, `icevrr`, `icegpu_ifpc` | test or opt-in words |

### Known issues (carried from 7.6k unless the row above fixes them)

- **WCN7860 firmware hang** at a run's end, sometimes: `icepcie_stopsafe` keeps PCIe0 powered under the driver so the
  run ends without a crash; the hang itself is open.
- **WindowServer crash at the end of a test run** after the GPU stops at the test-only reset timer. Open, low priority.
- **TRIM** costs ~8-10 s at each Data mount; `iceufs_trim=0` on the line turns it off.
- Not changed: the APFS volume keybag (password changes, keychain), Wi-Fi HT40, the light and motion sensors on the line,
  the DisplayPort audio rows that are only partly proven, and the one dock the external display was tested with.
- This update does not restate each test run of installs 7.7 to 7.16r5e: the rows of [porting.toml](porting.toml) carry
  the evidence the feature matrix holds, and rows without an own run are marked in-progress.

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
