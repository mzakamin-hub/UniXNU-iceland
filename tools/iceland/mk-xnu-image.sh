#!/bin/bash
# Make the armed iPadOS test image for `fastboot boot` (RAM only): U-Boot v8 + a ramdisk holding the XNU loader and
# its payload (one XNUP container: kernel, cmdline, loader). ABL passes iceland.xnu=once to U-Boot, which copies
# loader and payload out of the ramdisk (qcom_xnu_ramdisk) and makes "iPadOS test" the menu's default. Nothing on
# the tablet's storage is used.
#   mk-xnu-image.sh [OUT.img] [kernel cmdline]      (default: out/iceland-test/iceland-xnu-test.img, "-v bootcpu=1")
set -euo pipefail
BASE=$(cd "$(dirname "$0")/../.." && pwd)
OUT=${1:-$BASE/out/iceland-test/iceland-xnu-test.img}
CMDLINE=${2:--v bootcpu=1 cpus=8 joincore=1}
# the iPadOS run's default (XNU_ROOT=1, no cmdline given): the iPad's portrait display at the panel's own pixels,
# turned onto the landscape panel so it is upright with the front camera on top (owner, run ipad2, 30 Oct)
[ -n "${XNU_ROOT:-}" ] && [ -z "${2:-}" ] && CMDLINE="bootcpu=1 cpus=8 joincore=1 fbwidth=2400 fbheight=3392 fbrotate=270 loader_return_after=420"
# the wall-clock time: U-Boot v8's PMIC RTC answers EFI GetTime, the loader passes it as /chosen boot-epoch
# (an explicit epoch=SECONDS in CMDLINE still overrides it)
UB=${UB:-$HOME/mainline/build/uboot-v8/out}
PIN=$HOME/mainline/gh/iceland-u-boot/uboot.pin
KERNEL=${KERNEL:-$BASE/xnu-src/xnu-12377.121.6/BUILD/obj/mach.development.bcm2837}
LOADER=${LOADER:-$BASE/xnuloader/loader-iceland.efi}
W=$(mktemp -d); trap 'rm -rf "$W"' EXIT
# ABL ignores a header-v4 image's ramdisk (it builds it from vendor_boot + init_boot): the pack goes to U-Boot over
# USB instead (fastboot stage; v8's qcom_xnu_unpack), the image itself is U-Boot alone with iceland.xnu=once
PACK=${OUT%.img}-pack.bin
# XNU_ROOT=1: the iPadOS run. The image says iceland.xnu=root: U-Boot also loads the root image from the tablet's
# Fedora btrfs (/var/lib/iceland-xnu/system.apfs, md0); the pack carries the small boot volume (md1, RD_ROOT)
ARM=once RD=()
if [ -n "${XNU_ROOT:-}" ]; then
	ARM=root
	# XNU_DSP=1: iceland.xnu=rootdsp - U-Boot (v8 with patch 0021) also loads the audio DSP's images from the Fedora
	# root (adsp.mbn, adsp_dtb.mbn) and the loader passes them to the kernel's icedsp kit
	[ -n "${XNU_DSP:-}" ] && ARM=rootdsp
	RD_ROOT=${RD_ROOT:-$HOME/ipsw/work/ipad-root/root.apfs}
	RD=(ramdisk="$RD_ROOT")
fi
python3 "$BASE/xnuloader/mkpayload.py" -o "$PACK" kernel="$KERNEL" loader="$LOADER" "${RD[@]}" --cmdline "$CMDLINE" >/dev/null
. "$PIN"
python3 "$UB/mkbootimg/mkbootimg.py" --header_version 4 --kernel "$UB/dist/u-boot.bin.gz" \
	--cmdline "iceland.xnu=$ARM" --os_version "$BOOT_OS_VERSION" --os_patch_level "$BOOT_OS_PATCH_LEVEL" --output "$OUT"
{
	echo "image: $(basename "$OUT")  $(sha256sum "$OUT" | cut -d' ' -f1)"
	echo "pack: $(basename "$PACK")  $(sha256sum "$PACK" | cut -d' ' -f1)"
	echo "u-boot.bin.gz: $(sha256sum "$UB/dist/u-boot.bin.gz" | cut -d' ' -f1)"
	echo "loader: $(sha256sum "$LOADER" | cut -d' ' -f1)"
	echo "kernel: $(sha256sum "$(readlink -f "$KERNEL")" | cut -d' ' -f1)"
	echo "kernel cmdline: $CMDLINE"
	echo "armed: iceland.xnu=$ARM${RD_ROOT:+  md1: $(basename "$RD_ROOT") $(sha256sum "$RD_ROOT" | cut -d' ' -f1)}"
} > "$OUT.info"
# ESP=1: also the files of the route armed from Fedora over the network (U-Boot v8w in boot_b, patch 0022;
# tools/iceland/xnu-wifi-test.sh). OUT-esp/ holds payload.bin (= the pack: the same XNUP container, which U-Boot
# loads to ramdisk_addr_r as qcom_xnu_unpack copies it there; its "loader" entry is simply not used), the loader
# (identical to the pack's), MODE (once|root|rootdsp = the value Fedora arms: 0x58/0x59/0x5a) and SHA256SUMS.
# OUT-ramesp.img: U-Boot with iceland.xnu=esp<MODE>, the same run armed by the boot image instead of the PMIC cell,
# for a RAM test of the route from ABL's fastboot (`fastboot boot`, nothing written). The cmdline's boot-args go
# into the pack as always; for this route prefer no joincore (bootcpu=1 cpus=7): the loader's core then watches,
# returns the log of a hung kernel after 50 s and can feed the APSS watchdog (wdog=1).
if [ -n "${ESP:-}" ]; then
	E=${OUT%.img}-esp
	rm -rf "$E"; mkdir -p "$E"
	cp "$PACK" "$E/payload.bin"
	cp "$LOADER" "$E/loader-iceland.efi"
	echo "$ARM" > "$E/MODE"
	(cd "$E" && sha256sum loader-iceland.efi payload.bin > SHA256SUMS)
	python3 "$UB/mkbootimg/mkbootimg.py" --header_version 4 --kernel "$UB/dist/u-boot.bin.gz" \
		--cmdline "iceland.xnu=esp$ARM" --os_version "$BOOT_OS_VERSION" --os_patch_level "$BOOT_OS_PATCH_LEVEL" \
		--output "${OUT%.img}-ramesp.img"
	{
		echo "esp files: $(basename "$E")/ (mode $ARM)"
		sed 's/^/  /' "$E/SHA256SUMS"
		echo "ram test image: $(basename "${OUT%.img}-ramesp.img")  $(sha256sum "${OUT%.img}-ramesp.img" | cut -d' ' -f1)" \
			"(iceland.xnu=esp$ARM)"
	} >> "$OUT.info"
fi
cat "$OUT.info"
