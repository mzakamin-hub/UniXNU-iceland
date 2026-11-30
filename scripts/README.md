# Scripts

| Path | What it does |
| --- | --- |
| `apply-xnu.sh` | assembles the kernel source tree (xnu + dada base + `drivers/xnu/` + the patch series) |
| `check-publishable.sh` | checks the tree (and with `--history` every commit) for firmware, Apple material, secrets, personal data and GPL source; `publishable-allow.txt` lists the reviewed exceptions |
| `configure-paths.sh` | fills the path placeholders below in a copy of `auto/`, `install/`, `q7/` and `tools/` for your host |
| `auto/` | the automated tablet test loop: queue, collector, judge, rules per case, the GPU CI dispatcher |
| `install/` | the install-6.9 kit: build, QEMU twin and rehearsal, PC dry run, the one-range write and its rollback |
| `q7/q7-oc.sh` | the tablet test runner: one case per boot, battery and lock gates, boot over fastboot, console capture, return to Linux |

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
The tablet runs need an unlocked bootloader, U-Boot in the boot partition and Linux on the tablet's storage.
