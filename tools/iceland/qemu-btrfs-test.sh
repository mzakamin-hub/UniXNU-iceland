#!/bin/bash
# QEMU test of the phase-3 image delivery: U-Boot (qemu_arm64, built from the v8 tree with btrfs) loads the iPadOS
# root image from a btrfs laid out like the tablet's Fedora disk (GPT: 1 ESP, 2 ext4 /boot, 3 btrfs with the
# subvolume fedora-var, mounted compress=zstd:1, the image in a NOCOW directory), through a blkmap of the whole disk
# as v8 maps the "fedora" partition, to xnu_rootaddr; checks it (crc32); then, in "full" mode, starts the loader with
# "payload=<addr> rootimg=<addr>,<size>" as v8's xnu_boot does: the loader builds its window around the image and the
# kernel mounts it as md0.
#   qemu-btrfs-test.sh image              (as root: wsl.exe -d Ubuntu-24.04 -u root -- bash THIS image) the disk
#   qemu-btrfs-test.sh load|full [secs]   (as the user) the run; log in $W/serial.log
# env: IMG (root image, default ~/ipsw/work/ipad-root/system.apfs), ROOT (md1, default root.apfs next to it),
#      CMDLINE (kernel boot-args), LOADER (default: a QEMU build of loader.c with ESP_FILES_TEST and the local
#      iPad identity if there)
set -euo pipefail
export PATH=$PATH:/usr/sbin:/sbin
BASE=$(cd "$(dirname "$(readlink -f "$0")")/../.." && pwd)
U=${SUDO_USER:-$(stat -c %U "$BASE")}
H=$(getent passwd "$U" | cut -d: -f6)
IMG=${IMG:-$H/ipsw/work/ipad-root/system.apfs}
ROOT=${ROOT:-$(dirname "$IMG")/root.apfs}
# Apple material: the test disk lives next to the image (~/ipsw), not in the repository
W=${W:-$(dirname "$IMG")/qemu-btrfs}
DISK=$W/disk.img
ESP_MB=64 BOOT_MB=16
ROOTADDR=0x88000000     # QEMU RAM starts at 0x40000000: the loader's window base is 0x80000000 (RESIDENT_RD_OFFSET below)
MODE=${1:-load}; SECS=${2:-600}

if [ "$MODE" = image ]; then
	[ "$(id -u)" = 0 ] || { echo "image: run as root"; exit 1; }
	mkdir -p "$W"; chown "$U:" "$W"
	isz=$(stat -c %s "$IMG")
	bt_mb=$(( isz / 1048576 * 12 / 10 + 512 ))
	rm -f "$DISK"; truncate -s $(( (1 + ESP_MB + BOOT_MB + bt_mb + 1) * 1048576 )) "$DISK"
	printf 'label: gpt\nstart=2048, size=%dMiB, type=C12A7328-F81F-11D2-BA4B-00A0C93EC93B\nsize=%dMiB, type=BC13C2FF-59E6-4262-A352-B275FD6F7172\nsize=%dMiB, type=0FC63DAF-8483-4772-8E79-3D69D8477DE4\n' \
		$ESP_MB $BOOT_MB $bt_mb | sfdisk -q "$DISK"
	mkfs.vfat -F 32 --offset 2048 -n ESPTEST "$DISK" $(( ESP_MB * 1024 )) >/dev/null
	off=$(( (1 + ESP_MB + BOOT_MB) * 1048576 ))
	dev=$(losetup -f --show -o $off --sizelimit $(( bt_mb * 1048576 )) "$DISK")
	trap 'mountpoint -q "$W/mnt" && umount "$W/mnt"; losetup -d "$dev"' EXIT
	mkfs.btrfs -q -L fedora "$dev"
	mkdir -p "$W/mnt"; mount -o compress=zstd:1 "$dev" "$W/mnt"
	btrfs -q subvolume create "$W/mnt/fedora-root"; btrfs -q subvolume create "$W/mnt/fedora-var"
	mkdir -p "$W/mnt/fedora-var/lib/iceland-xnu"
	chattr +C "$W/mnt/fedora-var/lib/iceland-xnu"     # NOCOW: no compression, no checksums, one plain extent run
	cp "$IMG" "$W/mnt/fedora-var/lib/iceland-xnu/system.apfs"
	sync; umount "$W/mnt"
	chown "$U:" "$DISK"
	echo "image: $DISK ($(du -h "$DISK" | cut -f1) used), btrfs at +$off"
	exit 0
fi

[ -f "$DISK" ] || { echo "no $DISK: run '$0 image' as root first"; exit 1; }
UB=${UB:-$H/mainline/build/uboot-v8/qemu}
KERNEL=${KERNEL:-$BASE/xnu-src/xnu-12377.121.6/BUILD/obj/mach.development.bcm2837}
CMDLINE=${CMDLINE:-cpus=1 serial=3 fbwidth=2064 fbheight=2752}
J820=$H/ipsw/work/ipad-root/identity/identity-j820ap.h
cd "$BASE/xnuloader"
if [ -z "${LOADER:-}" ]; then
	ID=()
	[ -f "$J820" ] && ID=("-DIDENTITY_H=\"$J820\"" -DIDENTITY_IPAD=1)
	clang --target=aarch64-unknown-windows -ffreestanding -fno-builtin -fno-stack-protector -fshort-wchar \
	  -mgeneral-regs-only -O1 -Wall -Wextra -Wno-unused-parameter -DESP_FILES_TEST=1 "${ID[@]}" -c loader.c -o "$W/t.obj"
	lld-link /subsystem:efi_application /entry:efi_main /nodefaultlib /base:0xB0000000 /out:"$W/loader-iceland.efi" "$W/t.obj"
	LOADER=$W/loader-iceland.efi
fi
python3 mkpayload.py -o "$W/payload.bin" kernel="$KERNEL" ramdisk="$ROOT" \
	--cmdline "loader_return_after=$SECS $CMDLINE" >/dev/null
crc=$(python3 -c "import zlib,sys
c=0
with open(sys.argv[1],'rb') as f:
    for b in iter(lambda: f.read(1<<24), b''): c=zlib.crc32(b,c)
print('%08x' % c)" "$IMG")
blocks=$(( $(stat -c %s "$DISK") / 512 ))

cat > "$W/boot.cmd" <<EOF
echo "=== test: the Fedora disk as a blkmap, the root image from its btrfs (v8 xnu_boot, root) ==="
blkmap create fedora
blkmap map fedora 0 $blocks linear virtio 0 0
blkmap get fedora dev bdev
setenv xnu_rootaddr $ROOTADDR
setenv xnu_rootfile /fedora-var/lib/iceland-xnu/system.apfs
if load blkmap \${bdev}:3 \${xnu_rootaddr} \${xnu_rootfile}; then
	setenv xnu_rootsize \${filesize}
	echo "=== test: root image \${xnu_rootsize} bytes at \${xnu_rootaddr}, crc32 expected $crc ==="
	crc32 \${xnu_rootaddr} \${xnu_rootsize}
else
	echo "=== test: root image load FAILED ==="
	poweroff
fi
if test "$MODE" = full; then
	load virtio 0:1 \${ramdisk_addr_r} /EFI/iceland-xnu/payload.bin
	load virtio 0:1 \${kernel_addr_r} /EFI/iceland-xnu/loader-iceland.efi
	setexpr pa \${ramdisk_addr_r} + 0
	setenv bootargs payload=\${pa} rootimg=\${xnu_rootaddr},\${xnu_rootsize}
	bootefi \${kernel_addr_r}:\${filesize}
	setenv bootargs
	echo "=== test: the loader is back in U-Boot ==="
fi
poweroff
EOF
"$UB/tools/mkimage" -A arm64 -T script -C none -d "$W/boot.cmd" "$W/boot.scr" >/dev/null
export MTOOLS_SKIP_CHECK=1
P="$DISK@@1048576"
mmd -D s -i "$P" ::/EFI ::/EFI/iceland-xnu </dev/null 2>/dev/null || true     # -D s: an existing one is fine (else mtools asks)
mcopy -o -i "$P" "$W/boot.scr" ::/boot.scr
mcopy -o -i "$P" "$LOADER" ::/EFI/iceland-xnu/loader-iceland.efi
mcopy -o -i "$P" "$W/payload.bin" ::/EFI/iceland-xnu/payload.bin

echo "qemu-btrfs-test.sh: $MODE, log $W/serial.log"
timeout $(( SECS + 900 )) qemu-system-aarch64 -M virt,gic-version=3 -cpu ${QEMU_CPU:-cortex-a710,pauth-impdef=on} \
  -smp 1 -m ${QEMU_RAM_GB:-12}G -accel tcg,tb-size=512 \
  -bios "$UB/u-boot.bin" -drive file="$DISK",format=raw,if=virtio \
  -display none -serial stdio -monitor none -no-reboot > "$W/serial.log" 2>&1 || true
grep -a -E "=== test|bytes read|crc32 for|CRC32 for|==> |u-boot: |phys window|largest free|resident|root image|jumping to|kernel returned|Darwin Kernel Version|=== init|panic|XNULOADER: done" \
  "$W/serial.log" | cut -c1-160 | head -60
