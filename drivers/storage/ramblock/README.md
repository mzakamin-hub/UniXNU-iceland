# RamBlock: the Data store disk

`iceland-ice3.patch` is this port's change to UniXNU's RamBlock component (UniXNU/RamBlock 737f6da,
BSD-2-Clause-Patent), applied with `git apply -p1` in a RamBlock checkout at that commit. Its `NativeRamBlock.cpp` is
linked into the kernel through the source storage archive (`tools/host/build-source-storage.sh`, `--ramblock`):

- ice1: the sparse disk's pages come from 1 MiB kmem runs instead of one 4 KiB zone allocation each, with an opt-in cap
  on the pages writes add (`ramblock_volatile_mb`);
- ice2: `data-ssd=0` leaves the solid-state device characteristics out; the old word `sheng-data-reset=` is still read
  when `data-reset=` is absent;
- ice3 (install 7.6k): the Data disk's transfer shape and UNMAP. `icestor_lim` publishes the UFS host's (or LUN 0's)
  transfer limit as the disk's maximum transfer (method: UniXNU-caihong, advertised transfer limits), `icestor_wave`
  stages 1 MiB instead of 128 KiB, and `iceufs_trim=1` advertises unmap and unmaps the whole pages of each extent APFS
  frees (`DirectUnmap.h`; method: yzddmr6/onepluspad-2pro-macos c7c8bc3, BSD-2-Clause-Patent, written for this
  RamBlock). `iceufs_trim=1` is built into the install-7.6k kernel; `iceufs_trim=0` on the line turns it off.

The first publication's ice2-only patch (`iceland-ice2.patch`) is in this repository's history.
