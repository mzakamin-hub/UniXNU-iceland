# Scripts

| Path | What it does |
| --- | --- |
| `apply-xnu.sh` | assembles the kernel source tree (xnu + dada base + `drivers/xnu/` + the patch series) |
| `check-publishable.sh` | checks the tree (and with `--history` every commit) for firmware, Apple material, secrets, personal data and GPL source; `publishable-allow.txt` lists the reviewed exceptions |
| `configure-paths.sh` | fills the path placeholders below in a copy of `auto/`, `install/`, `q7/` and `tools/` for your host |
| `auto/` | the automated tablet test loop: queue, collector, judge, rules per case, pulls, the GPU CI dispatcher |
| `install/` | the install-6.9 kit: build, QEMU twin and rehearsal, PC dry run, the one-range write and its rollback |
| `install/7.2/` | the install-7.2 kit (2 Dec 2026): the line maker, the payload and boot-image build, the one-range write with its owner-yes gate (used on 2 Dec 2026), and the rollback to 7.1 (kept as written; the 7.1 image it needs no longer exists) |
| `install/7.3/` | the install-7.3 kit (2 Dec 2026), as 7.2's: `b73.sh` builds and checks the kit (7.2's line + `icegpu_uifloor=1000`, the add-on of `configs/gpu-addon.pins`), the one-range write (`--owner-yes-install-7.3`, used on 2 Dec 2026) and the rollback to 7.2 (`--owner-yes-rollback-7.2`) |
| `install/7.6k/` | the install-7.6k kit (8 Dec 2026): `b76k.sh` builds and checks the kit (the line of `configs/install-7.6k-kernel-args.toml`, the add-on of `configs/gpu-addon.pins`, the kernel's built-in list), `mk-ip76k.py` / `ip76k-payload.sh` / `e03-mk-slots76k.sh` the payload and boot image, `c76k-copy.sh` the copy to the tablet's Linux, the one-range write (`--owner-yes-install-7.6k`, used on 8 Dec 2026) and the rollback to 7.5 (`--owner-yes-rollback-7.5`); both have a PC-only `--pc-check` |
| `install/7.20-sipoff/` | the install-7.20-sipoff kit (23 Dec 2026): `ip720-payload.sh`, `c720-sipoff-copy.sh`, `check-addon-noclients2.py`, `s4-slot-i791-local.sh`, `s4-slot-i791back-local.sh`, `s4-slot-i791back718-local.sh`, `step1-macos-boot-local683-batt.sh`, `img.sh` |
| `install/7.16r5e/` | the install-7.16r5e kit (16 Dec 2026): `ip716r5e-payload.sh` builds the payload and boot image from the kernel, add-on (`configs/gpu-addon.pins`) and line (`configs/install-7.16r5e-kernel-args.toml`) and checks them, `mk-cinst17.py` makes the test case, `c716r5e-sipoff-copy.sh` copies the image to the tablet's Linux, `s4-slot-i784-local.sh` is the one-range write with its owner gate and `s4-slot-i784back-local.sh` the rollback to 7.15; `step1-macos-boot-local683-batt.sh` and `img.sh` are the helpers they call |
| `q7/q7-oc.sh` | the tablet test runner: one case per boot, battery and lock gates, boot over fastboot, console capture, return to Linux; the case table at its end is the one the runs in `docs/test-results.md` used |

These scripts are the project's working automation, published as they ran, with host paths replaced by placeholders:

| Placeholder | Meaning |
| --- | --- |
| `${ICELAND_ROOT}` | the project root on the Linux host (`build/`, `research/` below it) |
| `${ICELAND_ROOT_WIN}`, `${WSL_HOME_WIN}` | the same paths as Windows sees them through WSL |
| `${LEAD_DIR}`, `${LEAD_DIR_WIN}` | the runner's working folder (cases, outputs, locks) |
| `${WIN_HOME}`, `${WIN_HOME_WIN}` | the Windows user profile |
| `${IPSW_DIR}` | where the macOS 27.3 IPSW is unpacked |
| `${TABLET_IP}`, `${TABLET_SSH_KEY}` | the tablet's address on your network and the SSH key for its macOS user |

Paths under `${ICELAND_ROOT}/build/private/` hold the built kits, firmware packs and keys; they never leave the host.
The tablet runs need an unlocked bootloader, U-Boot in the boot partition and Linux on the tablet's storage. The
install kits write only with an explicit owner word on the command line (`--owner-yes-install-7.2`), check the range's
previous content first and read it back.
