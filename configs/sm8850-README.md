# device/sm8850: the SoC half of the iceland port

Stage S1, from BRINGUP-PLAN-UNIXNU-WAY.md section 2: the SoC facts that today are spread over the loader's
`struct platform` (base/xnuloader/loader.c:1170-1268), driver header comments and the plan's section 5.

| File | What it is |
|---|---|
| `soc.toml` | SM8850P "CanoeP" as this board has it: CPUs and PSCI, GICv3, apps-SMMU and the stream IDs this port needs, UFS/PHY/ICE, the GENI serial engines, display, GPU/GMU, PCIe0, the APSS watchdog. Every value carries the line of the flat device tree it came from. |

This directory is a record and, later, the home of SoC-level code. Nothing here is compiled in yet: the
loader still hard-codes those values (deviation D1), and the generator that would read them
(`base/tools/mkboard.py`) and the SoC DTS (`soc.dtsi`) do not exist.

## Where the values come from

`${ICELAND_ROOT}/build/wf/winaudit/dt/kaanapali-oneplus-iceland.flat.dts` is the tablet's own mainline device
tree, decompiled from the running kernel's DTB (release queue q90z). Line numbers in `soc.toml` refer to
that file, and each one names the node (`intc: interrupt-controller@17000000`, `apps_smmu: iommu@15000000`,
`ufs_mem_hc: ufs@1d84000`, ...). The board's own facts — regulators, GPIOs, the panel, touch, cameras,
the keyboard, audio, the battery — do not belong here; they stay in `device/iceland/`.

Two rules that have cost time on this project:

- **Linux is a specification, not a source.** Cite a node or a `file:function`; never paste GPL code.
- **Do not import another board's number.** UniXNU's sheng board sets `timebase-hz=24000000` for its
  SM8550; this SoC's CNTFRQ is 19.2 MHz, and the loader takes it from `CNTFRQ_EL0` rather than from a
  constant.

## What is still only in `loader.c`

The loader's `struct platform platform_iceland` (loader.c:1253-1268) holds the same facts as a C struct,
plus the board's framebuffer size, which is how it tells this device from dada. The move to a generated
header (S1: `board.toml` + `mkboard.py` -> `board_iceland.h`) is one table per commit, and the device-tree
dump must stay byte-identical while a value moves. `device/iceland/board.toml` already records the ADT
side of that move, table by table, with `loader.c` line references.

## What is missing

- `soc.dtsi`: the SoC-level device tree the board DTS will include. It starts from the same flat DTS.
- The stream IDs of the blocks this port reaches later (ADSP, USB DWC3, the pogo keyboard's GENI) are in
  the device tree but not listed in `soc.toml` yet; they are added when their area is brought up, so that
  every entry in `soc.toml` is a fact someone has used.
