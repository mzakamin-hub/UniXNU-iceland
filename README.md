# UniXNU iceland

macOS 27.3 (26C5035r) on the OnePlus Pad 4, codename `iceland`, with the Qualcomm SM8850 ("kaanapali",
Snapdragon 8 Elite Gen 5). The repository follows the layout of the UniXNU device repositories
([UniXNU-sheng](https://github.com/UniXNU/UniXNU-sheng)): a board description, a porting record, the board's drivers,
an ordered xnu patch series, tools, scripts and documentation.

The port runs from the tablet's own storage beside Linux (dual boot). It boots Apple's unmodified macOS 27.3 user
space with an xnu kernel built from Apple's open source release plus the changes in this repository.

## Status (2 December 2026)

Installed system on the test tablet: **install 7.3** (written 2 Dec 2026 ~10:26 and read back; not yet booted from
storage): the kernel of `patches/xnu-12377/` (source commit 83ad67cd, `kit2-dpa3`: install 7.1's kernel plus
DisplayPort audio, the same kernel as install 7.2), the GPU user-space add-on `addon-kit2-g3-1` built by
[iceland-gpu-userland](https://github.com/mzakamin-hub/iceland-gpu-userland) (branch `kit2-g3` 7ca67e82, the
compositor worker QoS of KIT3 G-1; hashes in `configs/gpu-addon.pins`), the storage drivers of `drivers/storage/`
and the boot line in `configs/install-7.3-kernel-args.toml` (install 7.2's line plus `icegpu_uifloor=1000`, the GPU UI
floor at 1000 MHz). Neither 7.3 change (the add-on, the floor) was run on the tablet before the write (the owner's
call), and the first boot re-primes the shader caches for the new GPU binaries. Install 7.2 is kept as the rollback.
The kernel was RAM-booted on the tablet with a USB-C dock and a TV before install 7.2 (runs `dpa2s`, `dpa3s`). What
changed since the first publication is in [docs/changelog.md](docs/changelog.md).

| Area | Works | Does not work yet |
| --- | --- | --- |
| Boot | RAM boot and boot from the tablet's storage (dual boot with Linux), 8 CPU cores with governor and idle, built-in boot arguments and argument sets, safe run end, GPU restart after a hang, interrupt-driven drivers instead of polling loops (audio DSP, battery, Wi-Fi, USB, Bluetooth, thermal sensors, video) | system sleep; boot takes ~130 s to the Finder |
| Storage | system disk read, a Data store that keeps changes, WriteBooster | APFS volume keybag (password changes, keychain) |
| Display and GPU | desktop on the 120 Hz panel at Retina 2x, Adreno 840 with Turnip and Metal for the system UI, direct scan-out, brightness and auto-brightness, hardware H.264 decode, a shader cache that settles after the first boot, 64 GPU address spaces; **external display over USB-C** (DisplayPort alt mode through a DP-to-HDMI dock: link trained at HBR2, 5.4 Gbit/s x 2 lanes, 1920x1080 at 60 Hz as a second macOS display, both plug orientations, hot plug) | rare picture glitches while moving windows, scaled modes, some Core Image paths; only one dock and its converter's placeholder EDID tested |
| Input | touchscreen, keyboard, power and volume keys | touch doze; touch and button interrupts proven idle only (off on the line until an attended test) |
| Connectivity | Wi-Fi (2.4 GHz; 5 GHz joins at HT20) with the macOS Wi-Fi menu, SSH over Wi-Fi, Bluetooth classic and LE (keyboard, mouse, phone), USB device mode, USB host (USB 2 and USB 3 storage, keyboards) | Wi-Fi HT40 |
| Audio | speakers, microphone (bottom), 24 MHz timebase, the audio DSP stops cleanly at the run's end (the DSP stop crash is fixed); **DisplayPort / HDMI audio**: a kernel test tone on the TV at both plugs; macOS's "DisplayPort" output device (2-channel LPCM 48 kHz) published as the default output, short playbacks and its volume slider proven in the log, clean removal at unplug | DisplayPort audio partly proven: continuous play, mute, unplug while playing, the second plug and the switch to the speakers are not in the log yet; the DisplayPort and speaker volumes may move together; multichannel and compressed formats |
| Camera | both sensors, frames through CoreMediaIO, QuickTime Player live preview and recording, Photo Booth capture | Photo Booth live viewfinder (fix written, not installed), FaceTime (needs an Apple ID sign-in) |
| Sensors and power | thermals and performance limits (threshold interrupts), battery reading | light and motion sensors off on the installed line (they share the audio DSP), charging under macOS partial |

Known issues are listed in [docs/changelog.md](docs/changelog.md#known-issues). Each row has its evidence in
[porting.toml](porting.toml) and [docs/test-results.md](docs/test-results.md).

## Structure

| Path | Contents |
| --- | --- |
| `porting.toml` | Areas, status, findings and evidence (the porting record) |
| `board.toml`, `feeds.toml` | Device configuration and pinned component sources |
| `proprietary-files.txt` | Firmware and Apple inputs a build needs (paths only: none of them is in this repository) |
| `configs/` | SoC description, the install-7.3 boot line and ADT variant, firmware and GPU add-on pins |
| `drivers/xnu/` | Board drivers added to the xnu tree (`bsd/dev/hakios_iceland_*`, `iokit/Native/*`, `iokit/Kernel/*`, `osfmk/arm64/*`, tests) |
| `drivers/storage/`, `drivers/softmetal/` | Storage drivers and the soft Metal plugin built outside xnu |
| `patches/xnu-12377/` | The install-7.2 / 7.3 kernel: changes to existing xnu and dada files, one patch per area |
| `patches/hakios/` | Changes to the HakiOS EFI loader and build environment |
| `tools/` | Host and tablet tools (image building, storage, test runners) |
| `scripts/` | Tree assembly, the test automation, the install kits, the publish check |
| `docs/` | Changelog, bring-up notes, decisions, survey conclusions, test results, licences |
| `ci/` | How the public GPU user-space CI plugs in |

## Kernel source

The kernel is Apple's [xnu-12377.121.6](https://github.com/apple-oss-distributions/xnu/tree/xnu-12377.121.6) with the
[hakios-arm64e-dada](https://github.com/superboyyy/hakios-arm64e-dada) kernel patch (commit 85896d8) as its base:

```sh
scripts/apply-xnu.sh ../xnu-iceland          # the install-7.2 / 7.3 kernel
```

See [docs/building.md](docs/building.md) for the toolchain, the inputs that must come from your own device and IPSW,
and the generated driver bindings. The first publication's series (the install-6.9 kernel and the next-kernel lanes
of 30 Nov 2026) stays in this repository's history at commit 0d9d074.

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
