# Bring-up notes

## Device

OnePlus Pad 4 (OPD2514), codename `iceland`, Qualcomm SM8850P "kaanapali" (CanoeP), 8 CPU cores in two clusters,
Adreno 840 GPU, 12 GB RAM, UFS 4 storage, a 120 Hz panel, WCN7860 Wi-Fi / Bluetooth, two cameras. The OS target is
macOS 27.3 (26C5035r); the device identity presented to macOS is a Mac (`board.toml` `[device]`).

## Boot chain

1. The stock bootloader (ABL) starts U-Boot (a local tree, not published) from the boot partition.
2. U-Boot loads the payload: UniXNU's DarwinBoot / UniXNU EFI path or the HakiOS EFI loader (`patches/hakios/`), which
   builds the Apple device tree (ADT) for the board and the Mac identity.
3. XNU starts from Apple's 26C5035r kernel collection with our kernel placed into it (XnuPrelink, `board.toml`).
4. macOS boots from a read-only system disk with a Data store that keeps changes (`drivers/storage/`), beside the
   tablet's Linux. Every run ends by closing storage and handing the tablet back to Linux.

The kernel runs at EL1 under the stock hypervisor (Gunyah). Physical access to some blocks goes through the
hypervisor's SMMU emulation, which is why several drivers use one plain load or store per register.

## Kernel structure

- `drivers/xnu/bsd/dev/hakios_iceland_*.c`: the board drivers (CPU and governor, GPU, display and DSI, UFS, PCIe and
  Wi-Fi glue, Bluetooth, audio DSP, sensors, battery and charger, touch, buttons, backlight, camera, USB device and
  host, video decode).
- `drivers/xnu/iokit/Kernel/*` and `iokit/Native/*`: IOKit services macOS looks for (the Metal accelerator
  `AGXAccelerator`, the legacy framebuffer, HID, xHCI host, AES, null Ethernet, sleep, camera, Wi-Fi menu, backlight).
- `drivers/xnu/osfmk/arm64/*`: PSCI reset and power-off, platform sleep, memory telemetry, re-entry into U-Boot at a
  test run's end.
- `drivers/xnu/pexpert/arm/pe_builtin_args.c`: boot arguments built into the kernel, grouped in sets (`iceset=`).
- Every driver does nothing unless its boot argument (or a built-in default) asks for it; most features have an
  on / off word so a test can compare the two.

## Method

- Hardware facts come first from sheng (UniXNU-sheng, SM8550, the closest macOS port), then piano (SM8750), the
  device's own mainline Linux (facts only) and the stock dump. Each driver comment names its sources with a commit and a
  line.
- Each change is tested in QEMU first where it can be, then on the tablet in RAM, and only then written to storage
  with the owner's approval.
- The boot line is kept below 970 bytes (the owner's rule), so defaults move into the kernel as they pass.
