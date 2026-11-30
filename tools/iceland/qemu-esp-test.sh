#!/bin/bash
# QEMU test of the iceland loader's ESP paths: payload.bin read from a FAT disk, the log written only into the
# pre-made xnulog.bin after its header was verified. Uses a test build (-DESP_FILES_TEST=1) on QEMU's platform.
#   qemu-esp-test.sh [seconds] [cmdline]          (default 150 s, "-v")
set -e
export PATH=$PATH:/usr/sbin:/sbin
BASE=$(cd "$(dirname "$0")/../.." && pwd)
T=${1:-150}; CMDLINE=${2:--v}
W=$BASE/qemu/esp-test; rm -rf "$W"; mkdir -p "$W"
X=$BASE/tools/iceland/xnulog.py
KERNEL=$BASE/xnu-src/xnu-12377.121.6/BUILD/obj/mach.development.bcm2837

# the test loader
cd "$BASE/xnuloader"
clang --target=aarch64-unknown-windows -ffreestanding -fno-builtin -fno-stack-protector -fshort-wchar \
  -mgeneral-regs-only -O1 -Wall -Wextra -Wno-unused-parameter -DESP_FILES_TEST=${ESP_TEST:-1} -c loader.c -o "$W/t.obj"
lld-link /subsystem:efi_application /entry:efi_main /nodefaultlib /base:0xA1000000 /out:"$W/BOOTAA64.EFI" "$W/t.obj"
python3 mkpayload.py -o "$W/payload.bin" kernel="$KERNEL" --cmdline "$CMDLINE" >/dev/null

# the ESP: FAT32, 512-byte sectors, as small as will do
IMG=$W/esp.img
truncate -s 512M "$IMG"   # 4 KB clusters: FAT32 needs at least 65525 of them
mkfs.vfat -F 32 -s 8 -n ESPTEST "$IMG" >/dev/null     # 4 KB clusters, as the tablet's ESP
mmd -i "$IMG" ::/EFI ::/EFI/BOOT ::/EFI/iceland-xnu
mcopy -i "$IMG" "$W/BOOTAA64.EFI" ::/EFI/BOOT/BOOTAA64.EFI
mcopy -i "$IMG" "$W/payload.bin" ::/EFI/iceland-xnu/payload.bin
head -c $((4 << 20)) /dev/zero > "$W/xnulog.bin"
mcopy -i "$IMG" "$W/xnulog.bin" ::/EFI/iceland-xnu/xnulog.bin
read -r LBA BLOCKS BSZ < <(python3 "$X" fat-extent "$IMG" /EFI/iceland-xnu/xnulog.bin)
# HDR_BS=4096: the header counts in 4096-byte blocks, as Linux sees the tablet's ESP, while QEMU's disk has 512
HB=${HDR_BS:-$BSZ}
OFF=$((LBA * BSZ)); [ $((OFF % HB)) = 0 ] || { echo "file not aligned to $HB"; exit 1; }
python3 "$X" header $((OFF / HB)) $((BLOCKS * BSZ / HB)) "$HB" > "$W/hdr.bin"
dd if="$W/hdr.bin" of="$IMG" bs=1 seek="$OFF" conv=notrunc status=none
echo "xnulog.bin: LBA $LBA, $BLOCKS blocks of $BSZ"
# and a guard: a known pattern in the blocks right after the file, which must survive untouched
python3 -c "import sys; sys.stdout.buffer.write(b'GUARD-BLOCK-UNTOUCHED' * 1000)" | head -c $((BSZ * 8)) > "$W/guard.bin"
FREE_AFTER=$((LBA + BLOCKS))
dd if="$IMG" of="$W/guard-before.bin" bs="$BSZ" skip="$FREE_AFTER" count=8 status=none
sha256sum "$IMG" | cut -c1-16 > "$W/img-before.sha"

# run (the loader finds itself on the virtio disk; no -device loader payload)
cd "$BASE/qemu"
cp /usr/share/AAVMF/AAVMF_VARS.fd "$W/vars.fd"
timeout "$T" qemu-system-aarch64 -M virt,gic-version=3 -cpu max -smp 2 -m 6G -accel tcg,tb-size=384 \
  -drive if=pflash,format=raw,readonly=on,file=/usr/share/AAVMF/AAVMF_CODE.no-secboot.fd \
  -drive if=pflash,format=raw,file="$W/vars.fd" \
  -drive file="$IMG",format=raw,if=virtio \
  -display none -serial stdio -monitor none -no-reboot > "$W/serial.log" 2>&1 || true

# what the loader wrote, and what it must not have touched
mcopy -n -i "$IMG" ::/EFI/iceland-xnu/xnulog.bin "$W/xnulog-after.bin"
python3 "$X" text "$W/xnulog-after.bin" > "$W/xnulog.txt"
dd if="$IMG" of="$W/guard-after.bin" bs="$BSZ" skip="$FREE_AFTER" count=8 status=none
cmp -s "$W/guard-before.bin" "$W/guard-after.bin" && echo "blocks after the file: untouched" || echo "BLOCKS AFTER THE FILE CHANGED"
cmp -s <(head -c "$HB" "$W/xnulog-after.bin") "$W/hdr.bin" && echo "header block: untouched" || echo "HEADER CHANGED"
fsck.vfat -n "$IMG" >/dev/null 2>&1 && echo "FAT file system: clean" || echo "FAT CHECK FAILED"
grep -a -m8 -E "platform|esp|payload|esp log|jumping|Darwin Kernel|panic" "$W/serial.log" | cut -c1-150
echo "log file: $(wc -c < "$W/xnulog.txt") bytes of text"
