# What is not in this repository, and why

| Left out | Why | What is here instead |
| --- | --- | --- |
| Firmware (GPU GMU / SQE / ZAP, audio DSP, Wi-Fi and Bluetooth, touch, camera tuning) | Qualcomm / OnePlus property | `proprietary-files.txt` (paths), `configs/gpu-firmware.pins` (hashes) |
| Apple's kernel collection, OS volumes, trust caches, metallibs, shader corpus, SDK stubs (e.g. an IOGPU `.tbd`) | Apple property | build steps in `docs/building.md` |
| `iokit/Native/*/native_*_{addresses,stubs}_26C5035r.s` (12 files, `IcelandWatchdog` new since 30 Nov) | generated from Apple's 26C5035r kernel collection: they hold its symbol addresses | the generators (`gen_abi.py`, `gen_bindings.py`) beside each driver |
| Seven IOSurface accessor addresses of the 26C5035r collection quoted in `GopFramebuffer/UPSTREAM` (DP3) | addresses in Apple's kernel collection | the text says where they come from; the generator makes them |
| The kaanapali half of the QcomIris video driver (`tools/qcomiris-kaanapali/`: the VPU platform, the video clock controller, its host test, the buffer calculator and the video gains script; `tools/mk-qcomiris.sh`), including the video interrupt and poll-park changes of 1 Dec | GPL-2.0-only (it extends sheng's GPL-2.0 QcomIris core and follows Linux's iris and videocc drivers); the build recipe edits GPL sources | the kernel side (`drivers/xnu/bsd/dev/hakios_iceland_video.c` and the iceirq hooks); the upstreams are UniXNU-sheng's `drivers/QcomIris` and Linux's `drivers/media/platform/qcom/iris` |
| The other members of the source storage archive the install-7.6k kernel links (archive 150cc5aa; install 7.2's was f89de40b): UniXNU VerifiedRoot (`verified_root.c`, `xnu_crypto.c`, pinned upstream 974f043), Apple's `IOBlockStorageDevice.cpp` compiled as UniXNUBlockStorageDevice (IOStorageFamily 337.100.1, APSL-2.0, public), the generated headers, and `RootAnchor.c` | the first three are public upstream code used unchanged at a pin; `RootAnchor.c` is the owner's compiled-in verified-root anchor | `tools/host/build-source-storage.sh` names the pins; our storage sources are in `drivers/storage/` (from hakios-macos `stor-1` e2e68e6, the tree the archive was built from) and the RamBlock change in `drivers/storage/ramblock/` |
| EDID and DPCD dumps of the test monitor and dock | they identify one person's equipment (the logs redact the serial) | the parsed facts in `docs/changelog.md` |
| The kernel tree's committed `BUILD/obj` (5,424 files of build output; untracked in the source tree since K4) and its `.gitignore` | build products of Apple's sources | none needed |
| The App cryptex image (Safari) that install 7.4 wrote, and its verified-root manifest | Apple material | its role in `docs/changelog.md`; nothing of it here |
| GPL-derived kernel branches (`gpl-*`) | GPL code, kept private; none of it is in the published kernel sources | facts-only versions where the code is ours (e.g. `icemem_cwarn`) |
| A stray editor backup of `hakios_iceland_harvest.c` | not source | the file itself |
| The Wi-Fi driver object, its fetched Linux sources and the build recipe that edits Linux's MHI / QMI files | GPL-2.0 | `docs/wifi-ath12k.md` (upstream revisions) |
| The U-Boot tree | a separate local tree with its own upstream | not published |
| The iPadOS user space and the parked iPadOS 27 project | a separate project | not published |
| Owner keys (verified-root signing key, SSH keys), credentials, the login seed, identity headers | secrets | placeholders such as `${TABLET_SSH_KEY}` |
| Personal data (names, e-mail, network names, addresses, serial numbers, host names, user paths) | privacy | path placeholders (`${ICELAND_ROOT}`, `${HOME}`, `${LEAD_DIR}`) |
| The test tablet's own GPT GUIDs (userdata partition, LUN 0 disk) | unique to one device | an all-zero GUID that matches no device (docs/building.md, section 6) |
| Run logs, consoles, photos, crash reports | they hold device addresses and personal data | summaries in `docs/test-results.md` |
| Lane reports and session state files | internal working notes with private paths | condensed in `docs/` |

The kernel's dada base, which this repository does not copy, is public: Apple's xnu-12377.121.6 plus the
hakios-arm64e-dada kernel patch at 85896d8 (APSL-2.0, with libdeflate MIT and libzbitmap taken under MIT).
