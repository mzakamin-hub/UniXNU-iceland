# Licences and third-party notices

Full texts: [LICENSE](LICENSE) (BSD-2-Clause-Patent) and [LICENSES/](LICENSES). A per-file census of the licence
identifiers and copyright lines is in [docs/licences.md](docs/licences.md).

## Our work

Files we wrote for this port carry no other licence notice, or `SPDX-License-Identifier: BSD-2-Clause-Patent`, and are
under BSD-2-Clause-Patent (the licence the UniXNU device repositories use). This covers our new files in `drivers/`,
`tools/`, `scripts/`, `docs/`, `ci/` and the hand-written configuration.

## Changes to other projects

| Path | Changes | Licence |
| --- | --- | --- |
| `patches/xnu-12377/` | Apple's xnu-12377.121.6 and the hakios-arm64e-dada kernel layer | APSL-2.0, the licence of the files they change ([LICENSES/APSL-2.0.txt](LICENSES/APSL-2.0.txt)) |
| `patches/hakios/` | HakiOS (`base/` of hakios-arm64e-dada: EFI loader, build environment) | APSL-2.0, as HakiOS |
| `tools/host/iig-port-member-function-cast.patch` | Apple's iig | APSL-2.0 |

## Files that keep their own licence and attribution

| Files | Origin | Licence |
| --- | --- | --- |
| `drivers/xnu/iokit/Native/GopFramebuffer/` | UniXNU GopFramebuffer (ArmVirtPlatform contributors), see its `UPSTREAM` and `LICENSE` | BSD-2-Clause-Patent; `NativeGpuTrace.h` MIT |
| `drivers/xnu/iokit/Native/GopFramebuffer/DpFake.h` | UniXNU-piano's PianoDp fake display (lenzhang/UniXNU-xiaomipad8pro 5ba8df86), unchanged below its header | BSD-2-Clause-Patent, copyright its author as marked |
| `drivers/xnu/iokit/Native/IcelandAudio/` | after UniXNU-piano (lenzhang/UniXNU-xiaomipad8pro); `IcelandAudioVolume.h` after UniXNU-sheng PR #162 | BSD-2-Clause-Patent, copyright UniXNU-piano / UniXNU-sheng contributors |
| `drivers/xnu/iokit/Native/IcelandWatchdog/` | written our way after UniXNU-caihong's PadWatchdog (9977d5de) | BSD-2-Clause-Patent |
| `drivers/xnu/osfmk/arm64/iceirq.h`, `iceirq.c`, `iceirq_tlmm.c`, `iceirq_spmi.c` | a port of UniXNU-piano's `PianoIrq.h` (5ba8df86), with UniXNU ArmCpu's shared-line handling and UniXNU-sheng's ButtonProbe arbiter walk | BSD-2-Clause-Patent, copyright the UniXNU-piano authors and UniXNU contributors |
| `drivers/xnu/osfmk/kern/boot_callout_probe.h` | after CrossDarwin/UniXNU_macOS test_27's callout probe | BSD-2-Clause-Patent, copyright UniXNU contributors |
| `drivers/xnu/bsd/dev/hakios_iceland_usbcon.c` | parts after UniXNU-piano | BSD-2-Clause-Patent, copyright UniXNU-piano contributors |
| `drivers/xnu/bsd/dev/hakios_iceland_ucsi.h` | UniXNU | BSD-2-Clause-Patent |
| `drivers/xnu/bsd/dev/hakios_iceland_ath12k.c`, `hakios_iceland_bt.c`, `hakios_iceland_pcie.c` | board glue for the ath12k driver and the WCN7860 | BSD-3-Clause-Clear, as marked in each file |
| `drivers/softmetal/` | piano's NativeSoftMetal plugin (after macOS-DroidVM's NativeAdrenoMetalPlugin), see its `UPSTREAM` and `LICENSE` | BSD-2-Clause-Patent |
| `tools/iceland/*` marked `SPDX-License-Identifier: MIT` | ours, written under the MIT convention of hakios-arm64e-dada's `tools/` | MIT |
| `drivers/storage/` | after UniXNU storage components (RamBlock, SourceStorage, VirtioMmioBlock, sheng's ShengUfs design) | as marked in each file, BSD-2-Clause-Patent |
| `drivers/storage/ramblock/iceland-ice3.patch` | our change to UniXNU RamBlock 737f6da (ice1-ice3; `DirectUnmap.h` after yzddmr6/onepluspad-2pro-macos c7c8bc3) | BSD-2-Clause-Patent, as RamBlock |

Code ported from the projects below is named at the place it is used, with the upstream commit and file, as our
commits did.

## Credits

| Project | Licence | What this port took |
| --- | --- | --- |
| [UniXNU](https://github.com/UniXNU) (core, ArmCpu, GopFramebuffer, RamBlock, SourceStorage) | BSD-2-Clause-Patent; AdrenoMetal and metal2vulkan MIT | the boot chain, device-repository layout, GIC line sharing, storage, the display and GPU user-space route, the compositor worker QoS of install 7.3 (AdrenoMetal #84, UniXNU #346), NativeMetal (MIT; FastSync after its PR #69), the union lookup fixes behind Safari (native-union, ported), `dyld-align16k` (PR #345) (the GPU user space is built in [iceland-gpu-userland](https://github.com/mzakamin-hub/iceland-gpu-userland)) |
| [UniXNU-sheng](https://github.com/UniXNU/UniXNU-sheng) (SM8550) | BSD-2-Clause-Patent | the hardware reference for every hardware change: audio DSP / GPR / AudioReach, IPCC interrupts, the PMIC arbiter walk, the volume curve and stream ownership (PR #162), the macOS audio transports, ABI fixtures, the vnode table size, the UFS store's cached writes (ShengUfs c1ec2b5) |
| piano, [lenzhang/UniXNU-xiaomipad8pro](https://github.com/lenzhang/UniXNU-xiaomipad8pro) (SM8750) | BSD-2-Clause-Patent | the interrupt helper (PianoIrq), the DisplayPort survey order and fake second display, the audio device ABI, USB poll tiers, the soft Metal plugin |
| caihong, [breezeczz/UniXNU-caihong](https://github.com/breezeczz/UniXNU-caihong) (SM8650) | BSD-2-Clause-Patent | the IOWatchdog for watchdogd, DPU vblank and scan-out timing, the TLMM summary handler shape, NVRAM / SysCfg, advertised storage transfer limits (881a079 / e529d5d, breezecz) |
| elden, [Thxsry/unixnu-elden](https://github.com/Thxsry/unixnu-elden) (A830) | BSD-2-Clause-Patent (its GPL-2.0-only files: facts only) | the SE-DMA I2C engine, the VSync sequence lock, the GPU user client without default locking, the texture fix in the GPU user space |
| [yzddmr6/onepluspad-2pro-macos](https://github.com/yzddmr6/onepluspad-2pro-macos) (SM8750) | original code BSD-2-Clause-Patent (XNU patches APSL-2.0; Linux-derived files GPL-2.0-only: facts only) | the KIT3 gains: the TDM clock held across graph closes (the DSP stop fix), 64 GPU address spaces, per-thread CPU utilisation, display ordering at the latch, the coherence probe; "never stop the audio DSP"; the Data store's UNMAP / TRIM (c7c8bc3) and the touch-latency method (c10c805b, a942b19c), methods ported, code written for this port |
| [UniXNU/UniXNU-iceland](https://github.com/UniXNU/UniXNU-iceland) (SM8850P) | BSD-2-Clause-Patent (LICENSE added 28 Dec 2026; XNU patches APSL-2.0) | companion Iceland port: `sched_clutch` P-cluster `avoid_processor` migration, 5 s shutdown swapfile cap + WDT beat, Pogo cover keyboard/trackpad wake & Hall lid `GPIO98` clamshell (by `takasugl`, PRs `#2` & `#10`), 4-tier `perf-mode`/`thermal-unlock`, DPU layer/DFPS code (`hakios_iceland_dpu.c:201-258`, `:5803-6316`), Dual-SC8547D SuperVOOC 2.0 (`IcelandSuperVooc.cpp` in this public repo is an empty no-op stand-in stub; the published `7.33r2` prebuilt image still starts the engine by default — add `svooc=0` to disable) |
| [PiPiGaui/UniXNU-baldur](https://github.com/PiPiGaui/UniXNU-baldur) (SM8850P) | no licence file at repository root | 16 KiB VM page groundwork reference (`iceland-vm16k.patch`) |
| [brunostjohn/ios-on-switch-lmao](https://github.com/brunostjohn/ios-on-switch-lmao) | see upstream repository | 16 KiB VM page patch source referenced by `iceland-vm16k.patch` |
| [MiaM1ku/Y700-5th-Gen-macOS](https://github.com/MiaM1ku/Y700-5th-Gen-macOS) (SM8850) | BSD-2-Clause-Patent (XNU patches APSL-2.0) | reference for kernel/storage/scheduler ideas noted in project plans |
| [GuangYiDing/OPPO-Pad-Mini-macOS-Release](https://github.com/GuangYiDing/OPPO-Pad-Mini-macOS-Release) (SM8845P) | reference / issue & PR methods (see upstream licence files) | Issue `#107` CS validation bitmap protection, closed/unmerged PRs `#147`/`#148`/`#150` (methods cited), PR `#158` SpeakerBoost 7.0 ADSP closed-loop foundation (by `GaryLee3`), PR `#186` `IcelandCameraUserClient` auth & QcomIris hardening, open PR `#214` UFS reset unflushed-write guard, PR `#226` blind-sensor fail-safe, plus cited refs `#94`, `#123`, `#130`, `#131`, `#155`, `#190` |
| [GuangYiDing](https://github.com/GuangYiDing) (`NativeMetal`, `AdrenoMetal`, `UniXNU`) | MIT / BSD-2-Clause-Patent | `NMAdrenoMetal` Ray Tracing / OpenCL / `MTLBinaryArchive`, and GPU/SkyLight updates |
| [Mesa](https://gitlab.freedesktop.org/mesa/mesa) (freedreno / Turnip) | MIT | the shader constants loaded through the preamble (`load_shader_consts_via_preamble`), the method of NativeMetal patch 0044 (via filipnavara 4b41aac01a and breezecz b9c9743) |
| xifan-xifan/UniXNU-xiaomipad8pro | none used (no code taken) | the question behind `icewsmt` (which call holds WindowServer's main thread); method only, no code read |
| CrossDarwin/UniXNU_macOS | BSD-2-Clause-Patent | the callout / timer probe |
| pudding, SiLeDeAnSha/hakios-xnu-kernel-pudding | APSL-2.0 parts only | GPU restart and ECO facts |
| [hakios-arm64e-dada](https://github.com/superboyyy/hakios-arm64e-dada) | APSL-2.0 (libdeflate MIT) | the kernel base and the HakiOS loader and build environment |
| Linaro audioreach-topology | BSD-3-Clause | the DisplayPort playback graph and module identifiers |
| [joonhoekim/tb323fu-linux](https://github.com/joonhoekim/tb323fu-linux) (Linux on the Lenovo TB323FU, same SoC) | Linux code GPL-2.0 | facts only: the DisplayPort audio path (DISPLAY_PORT_RX_0), GPR reply sizes and service ids, "never stop the audio DSP at runtime", Bluetooth bring-up order |
| mainline Linux, Qualcomm downstream, Reixo0/nx809j-mainline | GPL-2.0 | facts only (register offsets, values, order), see below |
| Apple IOAudioFamily | APSL-2.0 | facts only (transport type codes) |

## Hardware facts from GPL sources

Several drivers name Linux drivers, device trees or Qualcomm downstream code (GPL-2.0) as the source of register
offsets, values and bring-up order. Those are facts; no GPL code is copied into this repository. Comments that say
"facts only" or "read by object" mark such references.

## Not distributed

- The Wi-Fi driver object (Linux ath12k with its MHI host and QMI code, built for xnu): it contains GPL-2.0 code and
  is not part of this repository. [docs/wifi-ath12k.md](docs/wifi-ath12k.md) names the upstream revisions.
- The kaanapali half of the QcomIris video driver (its platform, video clock controller and build recipe are
  GPL-2.0-only, like the QcomIris core they extend), see [docs/excluded.md](docs/excluded.md).
- Firmware, Apple binaries and Apple-derived data, see [docs/excluded.md](docs/excluded.md).
