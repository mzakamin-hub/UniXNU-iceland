# UniXNU iceland

macOS 27.3.1 (26C91) on the OnePlus Pad 4, codename `iceland`, with the Qualcomm SM8850 ("kaanapali",
Snapdragon 8 Elite Gen 5). The repository follows the layout of the UniXNU device repositories
([UniXNU-sheng](https://github.com/UniXNU/UniXNU-sheng)): a board description, a porting record, the board's drivers,
an ordered xnu patch series, tools, scripts and documentation.

The port runs from the tablet's own storage beside Linux (dual boot). It boots Apple's unmodified macOS 27.3.1 user
space with an xnu kernel built from Apple's open source release plus the changes in this repository.

## Status (27 December 2026)

Current installed release on tablet storage: **`install-7.33r2-sipoff`** (**macOS 27.3.1 / `26C91`**, kernel
`wave733-26C91` `b5bba991` — Waves 7.30–7.33 on top of `install-7.29r2-sipoff` `ad964258`, `105` prelinked kexts),
paired with `ss-w727` (`iceos_slot=2` zero-GPT-touch A/B slot-B storage support), `ath12k-w727.o` (`878bce6d`,
AWDL/AirDrop engine + Peach WCN7880/QCC2072 RX-descriptor adaptation + `mon_vdev`/`hw_scan` hardening),
`qcomiris-w730.o` (`QcomIris` PR #4/#6 + linear output & session persistence), GPU/user-space add-on
`INSTALLCAND-731` (`8bceef63…` / trustcache `7170d2c6…`, `90` members: `NMAdrenoMetal` `5b5e2af2` with Ray Tracing +
SIMD8x8 + BinaryArchive + OpenCL/GL, `unixnu-corefp-helper` + `libunixnu_music_bridge.dylib` for Apple Music FairPlay,
`org.iceland.w729tweaks.plist`, `UniXNU/AppleAuthStore` PRs `#6`–`#10`, and `26C91`-targeted `bluetoothd` +
`QcaBTType0.dylib`), ADT variant `configs/install-7.27-sipoff-adt-variant.toml` (`26C91` OS volume UUID
`F0E48403-5DA1-4FCB-9A47-9ECA8B7D9D5A`), and boot line `configs/install-7.33r2-sipoff-kernel-args.toml` (`934 B`,
67 words — `iceappleid=1`, `platform-sleep=1`, `pogo-kbd=4`, `pogo-w=1`). Verified on the 12 GB OPD2514 (`0` panics,
`0` SMMU/PAC faults, 100% DPU zero-copy `690/690` + `986/986` relbuf dispatches, live DFPS `120→144→90→120 Hz`,
**11.03 GiB** usable RAM on 12 GB OPD2514, `107` Prime `4.608 GHz` turbo ticks, 5-pipe 4-layer HW overlay engine ready (`act=0` — not yet dispatching active layers), SuperVOOC
2.0 charge pumps (**untested; in published `7.33r2` the engine starts by default — add `svooc=0` to the start line to keep it off**), `ADID`/`AMSACCOUNTSD` enabled, `DPU_PCC en=0`, SpeakerBoost 7.0 `mode=2 active=1`)
with the maker's **3.3 A (`3300 mA`) PD battery FCC safety cap** restored in `b5bba991` (removing the 5 A `OPLUS_SET_FCC` raise from `7.29`/`7.32`), and flashed to `macos-boot` on 27 Dec 2026 (`s4-slot-i807`, `47f25471…`, `outside v2 = 68fa088a`, `ro-baseline` PASS,
keeping `install-7.33-sipoff` in `i806`, `install-7.32-sipoff` in `i805`, `install-7.31-sipoff` in `i804`, `install-7.30-sipoff` in `i803`, and
`install-7.29r2-sipoff` in `i802` intact for instant rollback). Earlier `install-7.29r2-sipoff` remains in git history at
`61ecc9f3`, `install-7.28-sipoff` at `6f37371`, `install-7.27r2-sipoff` at `c5cacc2`, `install-7.27-sipoff` at `a14ab9cf`, `install-7.26-sipoff` at
`3eb90822`, `install-7.25-sipoff` at
`334d32b4`, `install-7.24-sipoff` at `ccf43d8f`, `install-7.23-sipoff` at `fb159f43`, `kernel-c6-721` at `b30c7987`,
`install-7.20-sipoff` at `e7170a70`, `install-7.16r5e` at `a059578f`.

Highlights since `install-7.29r2-sipoff` (`ad964258`..`b5bba991`, Waves 7.30–7.33r2 — DPU 13.0 Live DFPS & 4-Layer HW Overlays, 12 GB +401 MiB High-RAM Recovery & VM16K Base, Prime 4.608 GHz Turbo, Dual-SC8547D SuperVOOC 2.0 (untested; add `svooc=0` on 7.33r2), Pogo Wake + MTCompactV7 + Hall Lid, SpeakerBoost 7.0, NMAdrenoMetal & CoreFP):

- **PD Battery FCC Safety Fix (`hakios_iceland_battery.c`, `b5bba991` / `install-7.33r2-sipoff`)**:
  removes the Wave 7.29 / 7.32 `OPLUS_SET_FCC = 5000000 uA` (5 A) raise in both `charger_decide()` and
  `iceland_battmgr_prepare_sleep_fastcharge()`, restoring unconditional `fcc_lower()` enforcement of the maker's
  stock `OPD2513` table (`hakios_iceland_charger_plan.h`: **3.3 A / `3300 mA` PD**, `2200 mA` non-PD, `1600 mA` CDP,
  `600 mA` SDP) while keeping 9V/3A (27W) USB-PD VBUS input negotiation (`icechg_pd27w=1`) for system-load headroom.
- **DPU 13.0 Live `60 / 90 / 120 / 144 Hz` DFPS + 4-Layer HW Overlays (`hakios_iceland_dpu.c`, `NativeLegacyDisplay.cpp`, `HakiosIcelandBacklightUI.cpp`)**:
  factory `XN251_P_D_A0024` DSC timings for `60 / 90 / 120 / 144 Hz` exposed in macOS Displays modes, RW sysctl
  `hw.iceland.dpu_dfps_hz`, and IOKit `dpu-dfps-set`; heap-allocated 4-layer hardware overlay engine (`DMA1..DMA5`,
  `LM0..LM3` Stages 6..8, `9×32 MiB @ 0xA0000000`, `hw.iceland.dpu_ov_enable` / `hw.iceland.dpu_ov_stat`; currently `rdy=1 en=1 act=0`, awaiting compositor activation); DSPP PCC
  color matrix (`icedpu_pcc=0` default, live `kern.icedpu_pcc`) and cursor latch hardening.
- **12 GB OPD2514 High-RAM Maximization (+401.1 MiB) + `ICELAND_VM16K` Foundation (`arm_vm_init.c`, `machine_routines.c`, `pmap_data.h`, `pmap.c`, `vm_shared_region*.c`)**:
  raises outside RAM range capacity `16 → 24` and adds 3 verified 12 GB high-RAM banks (`0xae6c00000..0xaeec00000`,
  `0xaeec40000..0xaf0d80000`, `0xaf0da0000..0xaffd80000`) lifting usable macOS RAM from `10.64 GiB` to **`11.03 GiB`**
  (`hw.memsize=11,846,156,288`); ports `iceland-vm16k.patch` cleanly behind `#if defined(ICELAND_VM16K) && ICELAND_VM16K`.
- **Prime-Core `4.608 GHz` Turbo, 4-Tier `perf-mode` (0..3) & P-Cluster Scheduler (`hakios_iceland_cpu.c`, `sched_clutch.c`)**:
  perf-mode-gated `4.608 GHz` Prime boost (`hw.iceland.cpu_turbo_hits`), `hw.iceland.perf_mode` /
  `hw.iceland.thermal_unlock`, P-cluster `avoid_processor` migration, 5 s shutdown swapfile cap, and WDT beat.
- **Dual-SC8547D SuperVOOC 2.0 (Staged / Untested at 67 W), Pogo Wake + `MTCompactV7` Gestures + Hall Lid Clamshell (`IcelandSuperVooc.cpp`, `GeniI2c.c`, `IcelandPogoKeyboard.cpp`, `IcelandHidProbe.cpp`, `IcelandSleep.cpp`)**:
  dual SC8547D charge pumps (`master=0x49`, `slave=0x49`) probed at USB SDP (`0 W`, **untested on wall chargers; in published `7.33r2` the engine starts by default — add `svooc=0` to keep it off**), WCD939x USBSS mux, live `kern.icesvooc`, dark-charge standby,
  Pogo cover keyboard/trackpad wake + native `MTCompactV7` Apple Trackpad gestures, Hall lid `GPIO98` clamshell
  sleep/wake, and `NT36536` Double-Tap to Wake (`icetouch_d2w=1`).
- **SpeakerBoost 7.0 Closed-Loop ADSP, `NMAdrenoMetal` + `CoreFP`/`MusicBridge` & Companion Telemetry (`hakios_iceland_adsp.c`, `RedwoodBattery.cpp`, `tools/padctl`)**:
  OPD2513 6-amp `acdb` (`74/78`) TDM_SRC SpeakerBoost 7.0 (`iceamp_sboost=2`, `hw.iceland.sboost`); `INSTALLCAND-731`
  with `NMAdrenoMetal` `5b5e2af2` + Apple Music FairPlay (`CoreFP`/`MusicBridge`); 25 live CPU/GPU/SuperVOOC/PerfMode
  properties on `IOPMPowerSource` (`RedwoodBattery`) compatible with `PadMonitor`/`PadFpsHud`, plus `tools/padctl`.

Highlights since `install-7.28-sipoff` (`f41017d7`..`ad964258`, Wave 7.29 — 6-Speaker Bass/Bias Audio, USB-PD 27W + Bypass Charging, Peripheral Kexts, Button/Backlight/BT/Video Polish):

- **6-Speaker TFA9866 Woofer/Tweeter Bias + 5-Stage Bass-Forward DSP (`hakios_iceland_adsp.c`)**: programs hardware
  per-amp attenuation (`iceamp_bias=1` default: 4× woofers `0x34`/`0x36` at `0.0 dB`, 2× tweeters `0x37` at `-7.0 dB`)
  and adds a 5-stage fixed-point bass-forward speaker DSP mode (`icesnd_tone=2`, live-switchable via
  `kern.icesnd_tone=0|1|2`, strictly clamped to `snd_cap`).
- **USB-PD 9V/27W Input & Bypass Charging (`hakios_iceland_battery.c`, `hakios_iceland_charger_plan.h`)**:
  enables 9V/3A USB-PD input negotiation (`icechg_pd27w=1` default; the temporary 5A FCC raise from `7.29` was removed in `install-7.33r2-sipoff` to enforce the maker's 3.3 A PD battery FCC cap) plus a live
  `kern.unixnu_charge_limit` sysctl (`0` = off, `50..95`% with 5% hysteresis) for desk/bypass charging.
- **Expanded Prelink to `105` Kexts (`0` unresolved)**: adds `AppleUSBAudio`, USB-C CDC NCM/ECM + ASIX/Realtek Ethernet
  (`cdc`, `AppleUSBHostMergeProperties`, `cdc.ncm`, `cdc.ecm`, `ethernet.asix`, `realtek8153patcher`), and
  `IOGameControllerFamily` + `AppleGameControllerPersonality`.
- **Rotation-Aware Volume Keys, Power Long-Press Shutdown, Backlight Floor & Fast Shutdown**:
  `hakios_iceland_buttons.c` rotates Vol+/Vol- to match display orientation (`icebtn_rotvol=1`) and adds screen-on Power
  long-press (`>= 3 s`) clean shutdown (`icebtn_pwroff=1`); `HakiosIcelandBacklightUI.cpp` clamps slider-bottom brightness
  to a visible floor (`icebl_floor=80`); `IOPMrootDomain.cpp` bounds shutdown `waitQuiet()` from `30 s` to `3 s`.
- **Bluetooth & Video Hardening (`hakios_iceland_bt.c`, `qcomiris-w729.o`)**: WCN7860 post-sleep firmware crash-dump
  (`0x04 0xff .. 0x01 0x09/0x08`) auto-recovery + static BSS `chunk[256]` buffer; `qcomiris-w729.o` (`54d2f904`) adds
  `QcomIris` PR `#4` (omit `HFI_PROP_UBWC_STRIDE_SCANLINE` on linear output) and PR `#6` (VtHost device session
  persistence across short pauses + `dfin` close reply).

Highlights since `install-7.27r2-sipoff` (`689ad12b`..`f41017d7`, Wave 7.28 — Continuity BLE RPA, Extended DPCD 4K60, CS Bitmap Hardening, QcomIris & AuthStore):

- **Bluetooth Continuity AES-128 RPA Synthesis & 16-Slot Extended Advertising (`QcaBluetooth #8`)**: ported freestanding
  FIPS-197 AES-128 `ah(Local_IRK, prand)` RPA synthesis and 16-slot WCN7880 LE Extended Advertising tracking into
  `bsd/dev/hakios_iceland_bt_rpa.h` and `hakios_iceland_bt.c` (`icebt_rpa_adv=1` default, heap-allocated with zero
  `__DATA` growth), upgrading NRPA `0x2035` Continuity/AirDrop beacons to iCloud-resolvable RPAs once `Local_IRK` is
  learned.
- **USB-C DisplayPort 4K60 Extended Receiver Caps (`UniXNU-sheng #316`)**: `hakios_iceland_dp.c` now reads and strictly
  validates DP 1.3+ Extended Receiver Capability Field (`DPCD 0x02200`) when advertised in `DPCD 0x00e[7]`, unlocking
  2-lane HBR3 (`8.1 Gbps/lane`) 4K60 on USB-C docks that expose HBR3 only in extended DPCD.
- **Permanent CS Validation Bitmap Protection (`OPPO-Pad-Mini #107`)**: `ubc_subr.c`, `machine_routines.c`, `vm_protos.h`,
  and `vm_fault.c` never set `CS_BITMAP_SET` on `cs_text_fixup` or user timebase pages and reject `CS_BITMAP_CHECK` hits
  on `cs_text_fixup_page_targeted()`, preventing memory-pressure clean-page eviction from ever reverting the `26C91`
  `QuartzCore+0x5e8a68c` BGRA zero-copy fixup.
- **macOS 27.3 `MiniAppleKeyStore` Selectors (`AppleKeyStoreState #12`)**: added selectors `57` (`_aks_remote_peer_get_state`
  for `sharingd`/AirDrop), `88`/`105` (passcode change epilogue), and `94`/`107` (`SeSupportInRm`).
- **Video (`qcomiris-w728.o`, `QcomIris #3/#5`) & AuthStore (`INSTALLCAND-728`, `AppleAuthStore #6`–`#10`)**:
  `qcomiris-w728.o` recycles `HFI_GEN2_PICTURE_NOSHOW` frames cleanly without erroring and supports explicit encoder
  `420f` full-range color signaling; `INSTALLCAND-728` bundles fresh macOS 27.3 4K-signed `AppleAuthStore` (`6721554e`,
  dead-XPC `fairplayd` hardening, `sapd` fallback engine dir, and compat policy updates).

Highlights since `install-7.27-sipoff` (`38f67783`..`689ad12b`, Wave 7.27r2 — Display Zero-Copy, AWDL Live Activation & System Tuning):

- **100% DPU Zero-Copy `'BGRA'` & Accurate sRGB Colors**: updated `text-fixup0` in `pe_builtin_args.c` to the `26C91`
  `QuartzCore` offset (`dyld_shared_cache_arm64e.03+0x5e8a68c`, `08060037 -> 1f2003d5`) and switched
  `NativeLegacyDisplay.cpp` `fb-half` default from `1` (`kLinear`) to `2` (`kEncoded`), eliminating washed-out
  double-gamma colors and restoring **100% DPU direct zero-copy** (`0` CPU-converted frames, `WindowServer` CPU down
  to `<1%`).
- **Live AWDL / AirDrop Activation & Stability**: preserved `IFEF_AWDL` (`0x003e0000`) on `awdl0` in `bsd/net/dlil.c`
  and `bsd/net/kpi_interface.c`, matched `NativeNullEthernet.cpp` `awdl0` MAC derivation (`((b[0]^0x04)&0xfc)|0x02`) to
  `Ath12kWifi`, annotated `struct nw_wifi_awdl_events` callbacks in `nw_abi.h` with
  `__ptrauth(ptrauth_key_function_pointer, 0, 0)` to match `ath12k`'s `blraaz` (IA discriminator `0`), and hardened
  `ath12k-w727.o` (`20 s` unassociated-idle debounce before `awdl-only` monitor vdev, synchronous STA scan/vdev monitor
  preemption, and `if (!ar)` guard in `ath12k_mac_op_hw_scan()` abort cleanup).
- **VFS, Memory, Apple ID & Subsystem Tuning**: raised `ice_vnodes` default from `32768` to `78848` (`unix_startup.c`),
  dropped `vm_compressor=2` (restoring ADT `kern.vm_compressor=4`) and failing `icetouch_doze=3`, restored explicit
  `iceappleid=1` on the boot line (keeping `com.apple.adid` & `com.apple.amsaccountsd` live for Apple ID/Anisette), and
  added opt-in `iceiris_enc=1` (hardware video has not started on the installed driver; keep `icevideo=0`), `icewifi_scanask=1`, `icewifi_live=1`, and `icecpu_boostend=1`.

Highlights since `install-7.26-sipoff` (`b4997773`..`38f67783`, Wave 7.27 — macOS 27.3.1 / `26C91` A/B Rebase):

- **macOS 27.3.1 (`26C91`) Kernel & ABI Rebase**: regenerated all 632/632 Native ABI bindings (`*_addresses_26C91.s` +
  `*_stubs_26C91.s` across `GopFramebuffer`, `IcelandHid`, `IcelandUsbHost`, `IcelandWatchdog`, `NullEthernet`,
  `SoftwareAES`; 2,211/2,211 vtable slots & PAC diversities verified identical), applied upstream
  `darwin26-launch-constraint-kpi` (3 new AMFI KPI accessors), updated `XnuPrelink` `fileset-26C91-symbols.json` and
  `sb-rebind-26C91.py` (`0` unresolved refs, `0 B` `__DATA` growth), and updated `XNU_OWNER_{ROOT,CACHE,APP}_VOLUME_UUID`
  + ADT `root-matching`/`boot-uuid`/`apfs-preboot-uuid` to `26C91`.
- **Zero-Risk A/B Slot-B Staging (`iceos_slot=2`)**: extended `RootWindows` (`ss-w727`) to boot `26C91` `OS`, `SystemOS`,
  `AppOS`, and `SHNGROOT` v2 `VerifiedRoot` policies from reserved `os-b` + `systemos-b` with zero GPT changes, leaving
  Slot A (`26C5035r`), persistent `Data`, and Fedora (`/dev/sda16`) untouched.
- **26C91 Userland & Bluetooth (`INSTALLCAND-727`)**: ported `QcaBluetooth` to `26C91` `bluetoothd` (64/64 verified
  addresses, 52 patches + 11 capability slots) + `arm64e` `QcaBTType0.dylib`, built 4-module `26C91` trustcache
  (18,828 hashes), and preserved all Wave 7.25/7.26 gains (`awdl0`, Chrome/Claude `26.3.0`, ColorOS ICC, Metal 2).

Highlights since `install-7.25-sipoff` (`d6a0cbe6`..`b4997773`, Wave 7.26):

- **Chromium / Electron App Launch Fix (`RC_DARWIN_KERNEL_VERSION=26.3.0`)**: fixed `uname -r` reporting 5-digit XNU
  source version `12377.121.6` (which tripped Chromium's `MacOSMajorVersion()` `len <= 4` `brk #0` check), unblocking
  Google Chrome (`159.0.8154.113`) and Claude Desktop (`19.56994.1`) with zero `SIGTRAP`.
- **AWDL / AirDrop (`awdl0`) Bring-Up (`icewifi_awdl=1`)**: ported `UniXNU/Ath12kWifi` AWDL engine (`main` + PRs `#25`
  and `#26`) with Peach/WCN7880 (`ATH12K_HW_QCC2072_HW10`) monitor-ring RX-descriptor adaptation, plus `UniXNU-sheng`
  `awdl0` virtual P2P interface (`IcelandWifiAwdl.cpp`), `IO80211APIUserClient` shared-memory event pipe, and BT ch6
  coex; spawns under distinct `NativeNullAwdl` strictly after `en0` is named so `en0` and `awdl0` coexist cleanly.
- **Background Daemon & Idle Power Tuning**: auto-allows `amsengagementd` under `iceappleid=1` (drops `amsaccountsd`
  from 100% to 0% CPU), auto-allows `wifip2pd` under `icewifi_awdl=1`, lifts `com.apple.contextstored` under
  `ctxoff=0` (eliminates ~15,000 `dasd` `coreduet:context 4099` errors), and drops `iceidle_lock=0` to restore real
  display auto-dim and idle sleep (`PreventUserIdleDisplaySleep = 0`, `PreventSystemSleep = 0`).

Highlights since `install-7.24-sipoff` (`38a11e2f`..`d6a0cbe6`, Wave 7.25):

- **NativeMetal A840 virtual 32-lane compute SIMD-groups (`0214`, `UniXNU/NativeMetal` PR `#108`)**: compute kernels
  see 32-lane virtual SIMD-groups (`threadExecutionWidth == 32`, preserving full A840 hardware wave occupancy cap for
  barriers) for Apple MPS / MPSGraph / CoreML compatibility; green across all 24 `macos-26` CI steps.
- **Iris VPU 4.0 (`qcomiris-w725.o`, `OPPO-Pad-Mini` PRs `#147` + `#148`)**: interlaced H.264 streams cleanly fall
  back to VideoToolbox software decode instead of hanging, and macroblock picture-size session budgeting supports up
  to 5-7 concurrent 1080p decode sessions while keeping 4K bounded to 2-3 and reserving 1 slot for an encoder.
- **WCN7860 Wi-Fi (`ath12k-w725.o`, `UniXNU/Ath12kWifi` PR `#27`)**: recovers buffered group RX peer lookups after
  DTIM during STA power save without fabricating hardware decryption verdicts.
- **Factory Display Calibration (ColorOS QDCM → macOS ICC v2.4)**: read-only extraction of OnePlus Pad 4 (`XN251`)
  factory Display P3 primaries, gamma 2.2 (0.3% max fit error), and D65 white balance gains (`1.0 / 0.9785 / 0.9726`)
  installed automatically into `/Library/ColorSync/Profiles/Displays/` at boot.
- **Opt-in Magnetic Pogo Keyboard & Trackpad (`pogo-kbd=4`, `takasugl` via `UniXNU/UniXNU-iceland` PR `#2`/`#10`, not tested on this tablet)**: full keyboard,
  pointer, 2-finger scroll, 3/4-finger Mission Control swipes, and brightness keys (0 hardware touch when omitted).
- **Built-in Boot-Args Headroom (`17d128d0`)**: promoted 9 proven 7.24 kernel-only defaults into `PE_builtin_boot_args`
  (command line still wins), shrinking the tablet boot line from `952 B` to `819 B`.

Highlights since `install-7.23-sipoff` (`f816b83e`..`38a11e2f`, 7 commits):

- **Touch GENI SPI reliability + TouchCoalesce**: fixed `GSE_TX_FIFO_STAT` free-word check in `hakios_iceland_touch.c`,
  lowered download clock to 8 MHz with automatic fallback to GPIO bit-bang SPI (`218 ms` FW download = **28x faster**
  than bit-bang, 2/2 consecutive PASS in `w724a`/`w724b`), and added `icetouch_coal=8` stationary deadband filter
  (`UniXNU` PR `#441`).
- **Scheduler, NVRAM, Power & Daemons**: opt-in `sched-daemon-ecore=1` (`UniXNU` PR `#442` steers launchd daemons to
  SM8850's 6 M-cores), keep `/options` as live `IODTNVRAM` (`OPPO-Pad-Mini` PR `#150`), `IOServicePM` active queue flags
  (`UniXNU` PR `#438`), hardware-absent `com.apple.lskdd` disabled (`UniXNU-fuxi` PR `#73`), `RedwoodBattery` 100%-idle
  `poweradapter` broadcast dedup (`UniXNU-fuxi` PR `#76`), and SIP-safe `org.unixnu.securetoken-disable.plist`
  (`UniXNU` `68ce043a`).
- **Live ADSP QSH Sensors (`icesns=1`)**: enabled alongside audio over our lock-free FastRPC RX ring (all 6 sensors
  discovered; 3,825 accel + 1,553 lux live samples streamed in `w724b`).

Highlights since `kernel-c6-721` (`97e42576`..`f816b83e`, 19 commits):

- **Apple ID / FairPlay / KeyStore (`7.22` + Track A)**: `SoftwareAES` ECB/CTR + nullable IV + extra FairPlay UID0
  selectors, `MiniAppleKeyStore` KeyStoreStandIn, `/chosen/mac-address-wifi0` `en0` alignment (`IOPrimaryInterface`),
  audit-token `persona` lookup, per-process `WindowServer` `hv_vmm_present=1` under `iceappleid=1` (100% display swaps
  accepted with `/defaults/vmm-present=0`), and `/defaults` `insecure_hpr=1` + `fp-identity-scrambler-version=2`.
- **Stability & wireless (Track A)**: `vm_fault` CS bitmap fixup, GICv3 runaway IRQ storm guard, GPU IFPC-off before
  reset/SMMU switch, and Broadcom `0xFCE9` IRK translation to WCN7860 LE Resolving List.
- **SM8850P hardware drivers (Track B)**: DPU 13.0 UBWC 6.0 (`icedpu_ubwc=1`), lock-free 16-slot FastRPC RX ring
  (`icefrpc_ring=1`, `0-1 ms` sensors PD attach), dark-unplugged SOCCP battery throttle (`icebatt_slppoll=30000`), and
  in-kernel AGX OpenGL surface (`0x20`) + GL Broker (`0x0`) (`iceagx_gl=1`, live-verified against macOS 27.3 `IOSurface`
  KPIs). QUP4 SE0 GENI SPI touch (`icetouch_geni=1`) is shipped opt-in and left OFF by default after a 1-in-3 boot
  `reset state 0` failure at 12 MHz, keeping 100% reliable bit-bang SPI touch.
- **GPU & userland (Track C, `INSTALLCAND-723`)**: `NMAdrenoMetal.bundle` updated with PR #122 (`0213`, infeasible
  workgroup barrier rejection) plus `BaldurMetalGL.bundle`, `OPDTune.app`, and `baldur-osk`.

Verified `kernel-c6-721` (`97e42576`) RAM-boot results (`c6perf`, `c721a`, `c721b`; `SSV=p123sd2`, `LXV=w5g`):

- **Boot speed**: picture `17.85 s`, Finder `19.80 s` (sub-20 s), 0 panics / faults / alarms / underruns.
- **Memory (`iceram_more=1`)**: `hw.memsize=11433934848` (`+425.4 MiB` live reclaimed RAM), `3604 MB` 4K free RAM at 480 s.
- **Display & video**: `icevrr=60` (`0` underruns, `0` FIFO errors), `icevideo=1` (stage 6 verified), `icedpo_direct=1`.
- **Platform & power**: `iceusbh_t8=1`, `icecpu_gearoff=4`, `icecpu_ceil=2`, `icebatt_weak=1`, `icebatt_halt=1`,
  `icebatt_haltthr=1`, `icecsync_addr=1`.
- **Safe fallbacks**: `icepanel_hz=144` and `icewifi_sae=2` are built in and fall back safely until the matching
  display-clock / SAE driver hooks are present (the radio object `ath12k-w5g` carries the `LXV=w5g` regulatory tables).
- **Preserved from 7.20**: `iceufs_late=1`, `icemic_od=1`, `icesnd_tone=1` (and 56-byte SPF V2 micfix).

Highlights since install 7.16r5e (`0bb87668`..`65d9e954`, 178 commits):

- **Audio (P123-96 / P123-95 / P123-97)**: 56-byte SPF V2 `DATA_RSP_RD_DONE_V2` capture response parsing in
  `bsd/dev/hakios_iceland_adsp.c` (older 60-byte ABI still handled by payload length), mic capture gated to
  macOS audio server, quieter audio logging, and `icemic_od=1` enabled via kernel built-in defaults.
- **Storage (P123-90-D1)**: late-unit UFS recovery (`iceufs_late=1` built in) and `iceufs_trimskip=30`.
- **Display (P123-64)**: `icevrr` DSI-host watchdog and clean 120 Hz restore at run end.
- **Diagnostics**: `osfmk/arm64/hakios_icegap.c` read-only WindowServer frame-gap census (default off).
- **Helpers (`INSTALLCAND-720b`)**: updated `SoftwareUpdate`, `noupdate` v4, `guiquiet` v3, and `sysquiet` v4 plists
  for `launchd-disable=1`.

What the kernel brings since the last publication (install 7.6k, 8 Dec 2026; installs 7.7 to 7.16r5e):

- **DisplayPort out** (USB-C display): HBR3 and outputs wider than 2560, USB 3 beside a 2-lane DisplayPort, a double
  buffered, vblank-latched and write-combined output path with its own bandwidth vote, scaled and letterboxed modes
  (Mirror), plug and recovery fixes, and docks that are not powering the tablet: the VBUS rule follows a fresh UCSI
  connector status, an unpowered sink partner gets VBUS at once, and an unplugged output publishes no usable mode.
- **Wi-Fi**: 802.11ax and 802.11be on one link, TWT, block-ack windows up to 256, larger transmit and receive rings,
  checksums by the radio, recovery from a WMI hang, the firmware's own regulatory domain gives the transmit power,
  and receive batching: each frame is queued on the input queue and flushed per driver pass (64 frames by default).
- **GPU, CPU and display timing**: fence-deadline GPU boost, GPU hang recovery that skips only the hung job, the
  fence wait ending at the GPU completion interrupt, the CPU governor following touch and the thermal trips of the
  device tree, window-server thread placement, interrupt spreading, a timed present, and the idle vblank tick.
- **Camera**: the sensor PLLs go back into reset before a re-start, and the exposure avoids banding under mains light.
- **Input**: a built-in Apple multitouch trackpad beside the digitizer, touch noise isolation, doze retries, and the
  stylus (NT36536 pressure, tilt and barrel buttons) published as a HID pen.
- **Storage**: UFS host reset and requeue, 31 queued tags with a flush barrier, WriteBooster and TRIM as in 7.6k.
- **System**: a read-only SysCfg service (Safari's per-page MobileGestalt wait is gone), the battery bank child, the
  macOS Low Power Mode honoured by the CPU and GPU governors, shorter and quieter launch-daemon lists, deeper sleep
  states behind one master word, and the system volume's protection relaxed only when `icecsr_fs=1` is on the line.

Some of these are off by default and listed with their words in [docs/changelog.md](docs/changelog.md): the idle vblank
tick (`icedisp_vbidle`), deeper sleep (`icesleep_deep`), the pen (`icepen`) and the GPU wake boost fix (`icegpu_wakend`).
The details and the known issues are in the changelog.

| Area | Works | Does not work yet |
| --- | --- | --- |
| Boot | RAM boot and boot from the tablet's storage (dual boot with Linux), 8 CPU cores with governor and idle, built-in boot arguments and argument sets, safe run end, GPU restart after a hang, interrupt-driven drivers instead of polling loops (audio DSP, battery, Wi-Fi, USB, Bluetooth, thermal sensors, video), a quiet installed system | deeper system sleep is behind a word that is off by default; boot takes ~130 s to the Finder |
| Storage | system disk read, a Data store that keeps changes, WriteBooster, TRIM of the Data store's freed space | APFS volume keybag (password changes, keychain) |
| Display and GPU | desktop on the 120 Hz panel at Retina 2x, Adreno 840 with NativeMetal (WindowServer and every app) and Turnip, no picture glitches while moving windows, direct scan-out, brightness and auto-brightness, software H.264 decode (hardware video has not started on the installed driver), a shader cache that settles after the first boot, 64 GPU address spaces; **external display over USB-C** (DisplayPort alt mode through a DP-to-HDMI dock: link trained at HBR2, 5.4 Gbit/s x 2 lanes, 1920x1080 at 60 Hz as a second macOS display, both plug orientations, hot plug) | scaled modes, some Core Image paths; only one dock and its converter's placeholder EDID tested |
| Input | touchscreen, keyboard, power and volume keys, a built-in multitouch trackpad, touch noise isolation, the stylus as a HID pen (word `icepen`, off by default) | touch doze; touch and button interrupts proven idle only (off on the line until an attended test) |
| Apps | Finder, System Settings, QuickTime Player, Photo Booth capture, Safari launches (RAM-boot proof) | Safari page loads over Wi-Fi not tested yet |
| Connectivity | Wi-Fi (2.4 GHz; 5 GHz joins at HT20) with the macOS Wi-Fi menu, SSH over Wi-Fi, Bluetooth classic and LE (keyboard, mouse, phone), USB device mode, USB host (USB 2 and USB 3 storage, keyboards) | Wi-Fi HT40; a WCN7860 firmware hang in 3 of 203 runs |
| Audio | speakers, microphone (bottom), 24 MHz timebase, the audio DSP stops cleanly at the run's end (the DSP stop crash is fixed); **DisplayPort / HDMI audio**: a kernel test tone on the TV at both plugs; macOS's "DisplayPort" output device (2-channel LPCM 48 kHz) published as the default output, short playbacks and its volume slider proven in the log, clean removal at unplug | DisplayPort audio partly proven: continuous play, mute, unplug while playing, the second plug and the switch to the speakers are not in the log yet; the DisplayPort and speaker volumes may move together; multichannel and compressed formats |
| Camera | both sensors, frames through CoreMediaIO, QuickTime Player live preview and recording, Photo Booth capture | FaceTime (needs an Apple ID sign-in); the PLL reset and anti-banding exposure are in the installed kernel |
| Sensors and power | thermals and performance limits (threshold interrupts), battery reading, battery health and cycle count | light and motion sensors off on the installed line (they share the audio DSP), charging under macOS partial |

Known issues are listed in [docs/changelog.md](docs/changelog.md#known-issues). Each row has its evidence in
[porting.toml](porting.toml) and [docs/test-results.md](docs/test-results.md).

## Structure

| Path | Contents |
| --- | --- |
| `porting.toml` | Areas, status, findings and evidence (the porting record) |
| `board.toml`, `feeds.toml` | Device configuration and pinned component sources |
| `proprietary-files.txt` | Firmware and Apple inputs a build needs (paths only: none of them is in this repository) |
| `configs/` | SoC description, the install-7.16r5e boot line and ADT variant, firmware and GPU add-on pins |
| `drivers/xnu/` | Board drivers added to the xnu tree (`bsd/dev/hakios_iceland_*`, `iokit/Native/*`, `iokit/Kernel/*`, `osfmk/arm64/*`, `config/MASTER.arm64.iceland`, tests) |
| `drivers/storage/`, `drivers/softmetal/` | Storage drivers and the soft Metal plugin built outside xnu |
| `patches/xnu-12377/` | The install-7.16r5e kernel: changes to existing xnu and dada files, one patch per area |
| `patches/hakios/` | Changes to the HakiOS EFI loader and build environment |
| `tools/` | Host and tablet tools (image building, storage, test runners) |
| `scripts/` | Tree assembly, the test automation, the install kits, the publish check |
| `docs/` | Changelog, bring-up notes, decisions, survey conclusions, test results, licences |
| `ci/` | How the public GPU user-space CI plugs in |

## Kernel source

The kernel is Apple's [xnu-12377.121.6](https://github.com/apple-oss-distributions/xnu/tree/xnu-12377.121.6) with the
[hakios-arm64e-dada](https://github.com/superboyyy/hakios-arm64e-dada) kernel patch (commit 85896d8) as its base:

```sh
scripts/apply-xnu.sh ../xnu-iceland          # the install-7.16r5e kernel
```

See [docs/building.md](docs/building.md) for the toolchain, the inputs that must come from your own device and IPSW,
and the generated driver bindings. The earlier series stay in this repository's history: the install-6.9 kernel and
the next-kernel lanes of 30 Nov 2026 at commit 0d9d074, the install-7.2 / 7.3 kernel (83ad67cd) at commit 7b1c951, the install-7.6k kernel (f0c52b1b) at commit 7988e677.

## Not in this repository

Firmware of any kind, Apple material (kernel collections, IPSW content, generated bindings with kernel addresses, SDK
stubs), keys, credentials and personal data, GPL source (Linux, ath12k's MHI / QMI, KGSL, the kaanapali half of the
QcomIris video driver), the U-Boot tree, and the parked iPadOS project. [docs/excluded.md](docs/excluded.md) lists
what was left out and why; `scripts/check-publishable.sh` checks a tree and its history.

## Licences and credits

Our own code is BSD-2-Clause-Patent ([LICENSE](LICENSE)). Code from other projects keeps its own licence and
attribution: xnu changes are APSL-2.0, UniXNU / sheng / piano / caihong / elden / yzddmr6 code BSD-2-Clause-Patent or
MIT, the ath12k glue BSD-3-Clause-Clear. GPL sources (mainline Linux, the TB323FU Linux port, Qualcomm downstream)
gave facts only. See [NOTICE.md](NOTICE.md) (with the credits) and [docs/licences.md](docs/licences.md).
