# UniXNU iceland

macOS 27.3 (26C5035r) on the OnePlus Pad 4, codename `iceland`, with the Qualcomm SM8850 ("kaanapali",
Snapdragon 8 Elite Gen 5). The repository follows the layout of the UniXNU device repositories
([UniXNU-sheng](https://github.com/UniXNU/UniXNU-sheng)): a board description, a porting record, the board's drivers,
an ordered xnu patch series, tools, scripts and documentation.

The port runs from the tablet's own storage beside Linux (dual boot). It boots Apple's unmodified macOS 27.3 user
space with an xnu kernel built from Apple's open source release plus the changes in this repository.

## Status

Installed system on the test tablet: **install 6.9** (30 Nov 2026): the kernel of `patches/xnu-12377/` (source
commit 642f4b87), the GPU user-space add-on built by [iceland-gpu-userland](https://github.com/mzakamin-hub/iceland-gpu-userland)
(run `all1-1`), the SysCfg ADT variant and the boot line in `configs/install-6.9-kernel-args.toml`.

| Area | Works | Does not work yet |
| --- | --- | --- |
| Boot | RAM boot and boot from the tablet's storage (dual boot with Linux), 8 CPU cores with governor and idle, built-in boot arguments, safe run end, GPU restart after a hang | system sleep; boot takes ~130 s to the Finder |
| Storage | system disk read, a Data store that keeps changes, WriteBooster | APFS volume keybag (password changes, keychain) |
| Display and GPU | desktop on the 120 Hz panel at Retina 2x, Adreno 840 with Turnip and Metal for the system UI, direct scan-out, brightness and auto-brightness, hardware H.264 decode | rare picture glitches while moving windows, scaled modes, some Core Image paths |
| Input | touchscreen, keyboard, power and volume keys | touch doze |
| Connectivity | Wi-Fi (2.4 GHz; 5 GHz joins at HT20) with the macOS Wi-Fi menu, SSH over Wi-Fi, Bluetooth classic and LE (keyboard, mouse, phone), USB device mode, USB host (USB 2 and USB 3 storage, keyboards) | Wi-Fi HT40, Type-C display out |
| Audio | microphone (bottom), 24 MHz timebase, the speaker path through the audio DSP | speaker level and per-stream ownership still being tuned (next-kernel lane AUD2) |
| Camera | both sensors, frames through CoreMediaIO, QuickTime Player live preview and recording, Photo Booth capture | Photo Booth live viewfinder (fix written, not installed), FaceTime (needs an Apple ID sign-in) |
| Sensors and power | thermals and performance limits, battery reading | light and motion sensors off on the installed line (they share the audio DSP), charging under macOS partial |

Each row has its evidence in [porting.toml](porting.toml) and [docs/test-results.md](docs/test-results.md).

## Structure

| Path | Contents |
| --- | --- |
| `porting.toml` | Areas, status, findings and evidence (the porting record) |
| `board.toml`, `feeds.toml` | Device configuration and pinned component sources |
| `proprietary-files.txt` | Firmware and Apple inputs a build needs (paths only: none of them is in this repository) |
| `configs/` | SoC description, the install-6.9 boot line and ADT variant, firmware pins |
| `drivers/xnu/` | Board drivers added to the xnu tree (`bsd/dev/hakios_iceland_*`, `iokit/Native/*`, `iokit/Kernel/*`, `osfmk/arm64/*`, tests) |
| `drivers/storage/`, `drivers/softmetal/` | Storage drivers and the soft Metal plugin built outside xnu |
| `patches/xnu-12377/` | The install-6.9 kernel: changes to existing xnu and dada files, one patch per area |
| `patches/xnu-12377-next/` | Next-kernel lanes, **untested on hardware** |
| `patches/hakios/` | Changes to the HakiOS EFI loader and build environment |
| `tools/` | Host and tablet tools (image building, storage, test runners) |
| `scripts/` | Tree assembly, the test automation, the install kit, the publish check |
| `docs/` | Bring-up notes, decisions, survey conclusions, test results, licences |
| `ci/` | How the public GPU user-space CI plugs in |

## Kernel source

The kernel is Apple's [xnu-12377.121.6](https://github.com/apple-oss-distributions/xnu/tree/xnu-12377.121.6) with the
[hakios-arm64e-dada](https://github.com/superboyyy/hakios-arm64e-dada) kernel patch (commit 85896d8) as its base:

```sh
scripts/apply-xnu.sh ../xnu-iceland          # the install-6.9 kernel
scripts/apply-xnu.sh ../xnu-iceland --next   # plus the next-kernel lanes (untested on hardware)
```

See [docs/building.md](docs/building.md) for the toolchain, the inputs that must come from your own device and IPSW,
and the generated driver bindings.

## Not in this repository

Firmware of any kind, Apple material (kernel collections, IPSW content, generated bindings with kernel addresses, SDK
stubs), keys, credentials and personal data, GPL source (Linux, ath12k's MHI / QMI, KGSL), the U-Boot tree, and the
parked iPadOS project. [docs/excluded.md](docs/excluded.md) lists what was left out and why;
`scripts/check-publishable.sh` checks a tree and its history.

## Licences

Our own code is BSD-2-Clause-Patent ([LICENSE](LICENSE)). Code from other projects keeps its own licence and
attribution: xnu changes are APSL-2.0, UniXNU / sheng / piano / caihong / elden code BSD-2-Clause-Patent or MIT,
the ath12k glue BSD-3-Clause-Clear. See [NOTICE.md](NOTICE.md) and [docs/licences.md](docs/licences.md).
