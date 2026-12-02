# RamBlock: the Data store disk

`iceland-ice2.patch` is this port's change to UniXNU's RamBlock component (UniXNU/RamBlock 737f6da,
BSD-2-Clause-Patent), applied with `git apply -p1` in a RamBlock checkout at that commit. Its `NativeRamBlock.cpp` is
linked into the kernel through the source storage archive (`tools/host/build-source-storage.sh`, `--ramblock`):

- ice1: the sparse disk's pages come from 1 MiB kmem runs instead of one 4 KiB zone allocation each, with an opt-in cap
  on the pages writes add (`ramblock_volatile_mb`);
- ice2: `data-ssd=0` leaves the solid-state device characteristics out; the old word `sheng-data-reset=` is still read
  when `data-reset=` is absent.
