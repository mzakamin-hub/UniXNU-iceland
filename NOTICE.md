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
| `patches/xnu-12377/`, `patches/xnu-12377-next/` | Apple's xnu-12377.121.6 and the hakios-arm64e-dada kernel layer | APSL-2.0, the licence of the files they change ([LICENSES/APSL-2.0.txt](LICENSES/APSL-2.0.txt)) |
| `patches/hakios/` | HakiOS (`base/` of hakios-arm64e-dada: EFI loader, build environment) | APSL-2.0, as HakiOS |
| `tools/host/iig-port-member-function-cast.patch` | Apple's iig | APSL-2.0 |

## Files that keep their own licence and attribution

| Files | Origin | Licence |
| --- | --- | --- |
| `drivers/xnu/iokit/Native/GopFramebuffer/` | UniXNU GopFramebuffer (ArmVirtPlatform contributors), see its `UPSTREAM` and `LICENSE` | BSD-2-Clause-Patent; `NativeGpuTrace.h` MIT |
| `drivers/xnu/iokit/Native/IcelandAudio/` | after UniXNU-piano (lenzhang/UniXNU-xiaomipad8pro) | BSD-2-Clause-Patent, copyright UniXNU-piano contributors |
| `drivers/xnu/bsd/dev/hakios_iceland_usbcon.c` | parts after UniXNU-piano | BSD-2-Clause-Patent, copyright UniXNU-piano contributors |
| `drivers/xnu/bsd/dev/hakios_iceland_ucsi.h` | UniXNU | BSD-2-Clause-Patent |
| `drivers/xnu/bsd/dev/hakios_iceland_ath12k.c`, `hakios_iceland_bt.c`, `hakios_iceland_pcie.c` | board glue for the ath12k driver and the WCN7860 | BSD-3-Clause-Clear, as marked in each file |
| `drivers/softmetal/` | piano's NativeSoftMetal plugin (after macOS-DroidVM's NativeAdrenoMetalPlugin), see its `UPSTREAM` and `LICENSE` | BSD-2-Clause-Patent |
| `tools/iceland/*` marked `SPDX-License-Identifier: MIT` | ours, written under the MIT convention of hakios-arm64e-dada's `tools/` | MIT |
| `drivers/storage/` | after UniXNU storage components (RamBlock, SourceStorage, sheng's ShengUfs design) | as marked in each file, BSD-2-Clause-Patent |

Code ported from sheng (UniXNU-sheng), piano, caihong (breezeczz/UniXNU-caihong), elden (Thxsry/unixnu-elden), pudding
(the APSL parts of SiLeDeAnSha/hakios-xnu-kernel-pudding) and UniXNU is named at the place it is used, with the
upstream commit, as our commits did.

## Hardware facts from GPL sources

Several drivers name Linux drivers, device trees or Qualcomm downstream code (GPL-2.0) as the source of register
offsets, values and bring-up order. Those are facts; no GPL code is copied into this repository. Comments that say
"facts only" or "read by object" mark such references.

## Not distributed

- The Wi-Fi driver object (Linux ath12k with its MHI host and QMI code, built for xnu): it contains GPL-2.0 code and
  is not part of this repository. [docs/wifi-ath12k.md](docs/wifi-ath12k.md) names the upstream revisions.
- Firmware, Apple binaries and Apple-derived data, see [docs/excluded.md](docs/excluded.md).
