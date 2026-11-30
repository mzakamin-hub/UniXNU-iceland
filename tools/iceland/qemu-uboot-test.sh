#!/bin/bash
# QEMU test of the U-Boot v8 path (stage 1b): U-Boot (qemu_arm64, built from the v8 tree on the PC only) loads
# payload.bin to ${ramdisk_addr_r} and the loader to ${kernel_addr_r}, passes "payload=<address>" as bootargs and
# runs bootefi - the command sequence of v8's xnu_boot. The loader must start the kernel, print the kernel's log on
# U-Boot's console and return to U-Boot.   qemu-uboot-test.sh [seconds] [cmdline]
# ESPLOG=1: the run armed from Fedora (patch 0022's xnu_boot with "esplog=1"): the ESP also holds a pre-made
# xnulog.bin (contiguous, header with its own place, 4096-byte header blocks as on the tablet with HDR_BS=4096); the
# loader must write its log and the kernel's into it, leave the header and the blocks after the file alone, and say
# in its exit status whether a kernel core may still run (U-Boot: "clean" / "dirty").
set -e
export PATH=$PATH:/usr/sbin:/sbin
BASE=$(cd "$(dirname "$0")/../.." && pwd)
T=${1:-200}; CMDLINE=${2:--v bootcpu=1}
UB=${UB:-$HOME/mainline/build/uboot-v8/qemu}
W=$BASE/qemu/uboot-test; rm -rf "$W"; mkdir -p "$W"
KERNEL=$BASE/xnu-src/xnu-12377.121.6/BUILD/obj/mach.development.bcm2837
X=$BASE/tools/iceland/xnulog.py

cd "$BASE/xnuloader"
clang --target=aarch64-unknown-windows -ffreestanding -fno-builtin -fno-stack-protector -fshort-wchar \
  -mgeneral-regs-only -O1 -Wall -Wextra -Wno-unused-parameter -DESP_FILES_TEST=1 -c loader.c -o "$W/t.obj"
lld-link /subsystem:efi_application /entry:efi_main /nodefaultlib /base:0xB0000000 /out:"$W/loader-iceland.efi" "$W/t.obj"
python3 mkpayload.py -o "$W/payload.bin" kernel="$KERNEL" --cmdline "$CMDLINE" >/dev/null

EXTRA=""; [ -n "${ESPLOG:-}" ] && EXTRA=" esplog=1"
cat > "$W/boot.cmd" <<EOF
echo "=== test: U-Boot loads the payload and the loader (v8 xnu_boot sequence${EXTRA}) ==="
load virtio 0:1 \${ramdisk_addr_r} /EFI/iceland-xnu/payload.bin
load virtio 0:1 \${kernel_addr_r} /EFI/iceland-xnu/loader-iceland.efi
setexpr pa \${ramdisk_addr_r} + 0
setenv bootargs payload=\${pa}${EXTRA}
if bootefi \${kernel_addr_r}; then echo "=== test: loader exit status: clean ==="; else echo "=== test: loader exit status: dirty ==="; fi
setenv bootargs
echo "=== test: the loader is back in U-Boot ==="
poweroff
EOF
"$UB/tools/mkimage" -A arm64 -T script -C none -d "$W/boot.cmd" "$W/boot.scr" >/dev/null

# the ESP as its own FAT32 image (4 KB clusters, as the tablet's), then put into the disk at 1 MiB
ESP=$W/esp.img
truncate -s 512M "$ESP"
mkfs.vfat -F 32 -s 8 -n ESPTEST "$ESP" >/dev/null
export MTOOLS_SKIP_CHECK=1
mmd -i "$ESP" ::/EFI ::/EFI/iceland-xnu
mcopy -i "$ESP" "$W/boot.scr" ::/boot.scr
mcopy -i "$ESP" "$W/loader-iceland.efi" "$W/payload.bin" ::/EFI/iceland-xnu/
if [ -n "${ESPLOG:-}" ]; then
	head -c $((8 << 20)) /dev/zero > "$W/xnulog.bin"
	mcopy -i "$ESP" "$W/xnulog.bin" ::/EFI/iceland-xnu/xnulog.bin
	read -r LBA BLOCKS BSZ < <(python3 "$X" fat-extent "$ESP" /EFI/iceland-xnu/xnulog.bin)
	HB=${HDR_BS:-$BSZ}
	OFF=$((LBA * BSZ)); [ $((OFF % HB)) = 0 ] || { echo "file not aligned to $HB"; exit 1; }
	python3 "$X" header $((OFF / HB)) $((BLOCKS * BSZ / HB)) "$HB" > "$W/hdr.bin"
	dd if="$W/hdr.bin" of="$ESP" bs=1 seek="$OFF" conv=notrunc status=none
	# a guard file in the clusters right after it (QEMU's U-Boot creates ubootefi.var on the ESP at boot: without
	# the guard that file would land there and the comparison would see U-Boot's write, not the loader's)
	python3 -c "import sys; sys.stdout.buffer.write(b'GUARD-BLOCK-UNTOUCHED' * 2000)" | head -c 32768 > "$W/guard.bin"
	mcopy -i "$ESP" "$W/guard.bin" ::/EFI/iceland-xnu/guard.bin
	read -r GLBA _ _ < <(python3 "$X" fat-extent "$ESP" /EFI/iceland-xnu/guard.bin)
	FREE_AFTER=$((LBA + BLOCKS))
	[ "$GLBA" = "$FREE_AFTER" ] || echo "(the guard file is at LBA $GLBA, not right after xnulog.bin)"
	dd if="$ESP" of="$W/guard-before.bin" bs="$BSZ" skip="$FREE_AFTER" count=8 status=none
	echo "xnulog.bin: LBA $LBA, $BLOCKS blocks of $BSZ (header blocks of $HB)"
fi
IMG=$W/disk.img
truncate -s 600M "$IMG"
echo 'label: gpt
start=2048, size=1048576, type=C12A7328-F81F-11D2-BA4B-00A0C93EC93B' | sfdisk -q "$IMG"
dd if="$ESP" of="$IMG" bs=1M seek=1 conv=notrunc status=none

timeout "$T" qemu-system-aarch64 -M virt,gic-version=3 -cpu max -smp ${QEMU_SMP:-2} -m 6G -accel tcg,tb-size=384 \
  -bios "$UB/u-boot.bin" -drive file="$IMG",format=raw,if=virtio \
  -display none -serial stdio -monitor none -no-reboot > "$W/serial.log" 2>&1 || true
grep -a -E "=== test|u-boot: |esp log|jumping to|core 1: |kernel returned|Darwin Kernel Version|panic\(cpu|XNULOADER: done|Application failed" \
  "$W/serial.log" | cut -c1-140
if [ -n "${ESPLOG:-}" ]; then
	dd if="$IMG" of="$W/esp-after.img" bs=1M skip=1 count=512 status=none
	mcopy -n -i "$W/esp-after.img" ::/EFI/iceland-xnu/xnulog.bin "$W/xnulog-after.bin"
	python3 "$X" text "$W/xnulog-after.bin" > "$W/xnulog.txt"
	dd if="$W/esp-after.img" of="$W/guard-after.bin" bs="$BSZ" skip="$FREE_AFTER" count=8 status=none
	cmp -s "$W/guard-before.bin" "$W/guard-after.bin" && echo "blocks after the file: untouched" || echo "BLOCKS AFTER THE FILE CHANGED"
	cmp -s <(head -c "$HB" "$W/xnulog-after.bin") "$W/hdr.bin" && echo "header block: untouched" || echo "HEADER CHANGED"
	[ "$(stat -c %s "$W/xnulog-after.bin")" = $((8 << 20)) ] && echo "file size: unchanged" || echo "FILE SIZE CHANGED"
	fsck.vfat -n "$W/esp-after.img" > "$W/fsck.txt" 2>&1 && echo "FAT file system: clean" ||
		{ echo "FAT check: $(grep -v '^fsck\|^$' "$W/fsck.txt" | head -3 | tr '\n' ' ')"; }
	# (QEMU's U-Boot keeps its EFI variables in a file on the ESP, ubootefi.var: that file, not the loader, is
	# what may change outside xnulog.bin here; the tablet's U-Boot stores none, EFI_VARIABLE_NO_STORE)
	echo "ESP root after: $(mdir -b -i "$W/esp-after.img" :: | tr '\n' ' ')"
	echo "log file: $(wc -c < "$W/xnulog.txt") bytes of text; $(grep -c 'KERNEL LOG' "$W/xnulog.txt") kernel log marker(s)"
fi
