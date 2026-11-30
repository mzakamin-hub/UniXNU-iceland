# Wi-Fi: the ath12k route

The tablet's WCN7860 is driven by Linux's ath12k driver, compiled as arm64e kernel code and linked into the kernel as
one object that exports only `nw_wifi_*` (the board boundary of UniXNU's Ath12kWifi, `include/nw_abi.h`).
`drivers/xnu/bsd/dev/hakios_iceland_pcie.c` brings PCIe0 and the chip up, `hakios_iceland_ath12k.c` runs the driver
and connects it to xnu's network stack, `hakios_iceland_wifimenu.c` and `iokit/Kernel/HakiosIcelandWifiMenu.cpp`
give macOS its Wi-Fi menu.

## Why the object and its build recipe are not here

The object contains Linux's MHI host and QMI library (GPL-2.0) next to ath12k itself (BSD-3-Clause-Clear), and our
build recipe edits those GPL files in place. Neither the object, nor the fetched sources, nor the recipe's GPL edits
are published. A kernel linked with the object must not be distributed as a binary.

## Upstream revisions the object is built from

| Input | Revision |
| --- | --- |
| Linux | v7.0.14: `drivers/net/wireless/ath/ath12k` (BSD-3-Clause-Clear), `drivers/bus/mhi/host`, `drivers/soc/qcom/qmi_interface.c`, `qmi_encdec.c` and the headers they include (GPL-2.0) |
| [UniXNU/Ath12kWifi](https://github.com/UniXNU/Ath12kWifi) | f6bf561f92cc42761bdd417fce1d53fe1db9477c: shim runtime, station, QRTR and PCI glue |
| ath12k WCN7860 series | the public ath12k WCN7860 enablement patches (hardware definition, SBS, 802.11d scan, regulatory fixes) |

The build compiles everything with `-mkernel` for arm64e and ties it into one relocatable object; the kernel links it
when present and runs without Wi-Fi otherwise.
