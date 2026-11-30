#!/bin/bash
# SPDX-License-Identifier: MIT
# S8-5, on the tablet's Fedora, READ ONLY: SHA-256 of LUN 0 outside the kernel's two write windows, run before and after
# the macOS boots that write (MACOS-REPLACES-BLISSROM.md section 4). The windows are LUN 0 blocks 45587712..61591039
# (data) and 61591040..61853183 (log); everything else the kernel must leave as it was. Run it as fedora-sha.sh is:
#   timeout 900 ssh -o ConnectTimeout=8 -o BatchMode=yes tablet 'bash -s' < s8p-outside.sh > s8p-outside-before.txt
# Lines "sha256 NAME FIRST+COUNT: HEX" (4096-byte blocks of LUN 0, the disk userdata is on):
#   A gpt-head 0+6, gpt-tail 61853691+5         LUN 0's GPT, as W1's writer hashed it
#   A userdata-head 36683776+8903936            the inner GPT, macos-boot, os-a, systemos-a, vroot-a, os-b, systemos-b
#   A userdata-tail 61853184+251                after the log window: the gap and the inner backup GPT
#   "outside: HEX" is the SHA-256 of the four A lines: it must not change.
#   B every other LUN 0 partition but `fedora`, by name: information only. The boot firmware may write some of them on
#     its own (misc, ssd, persist, rawdump); the kernel's range check cannot reach any of them.
# Not hashed: `fedora` (Fedora writes it) and LUN 0's unpartitioned tail (ABL's stray write at N-9). A reads about
# 36.5 GB, B about 15 GB.
set -u
set -o pipefail
fail() { echo "STOP: $*"; exit 1; }
[ -L /dev/disk/by-partlabel/userdata ] || fail "no /dev/disk/by-partlabel/userdata"
PART=$(readlink -f /dev/disk/by-partlabel/userdata)
pname=$(basename "$PART")
dname=$(basename "$(dirname "$(readlink -f /sys/class/block/$pname)")")
DEV=/dev/$dname
[ -b "$DEV" ] && [ -b "$PART" ] || fail "$DEV / $PART are not block devices"
sudo -n true 2>/dev/null || fail "sudo -n is refused (a password would be needed): nothing read"
[ "$(cat /sys/block/$dname/queue/logical_block_size)" = 4096 ] || fail "$DEV: logical block size is not 4096"
[ "$(cat /sys/block/$dname/size)" = $((61853696 * 8)) ] || fail "$DEV is not 61853696 x 4096 B"
p=/sys/class/block/$pname
[ "$(sed -n 's/^PARTNAME=//p' $p/uevent)" = userdata ] || fail "$pname is not PARTNAME userdata"
[ "$(cat $p/start)" = $((36683776 * 8)) ] && [ "$(cat $p/size)" = $((25169659 * 8)) ] || fail "$pname is not at 36683776+25169659"
[ "$(lsblk -dno PARTUUID "$PART" | tr 'A-F' 'a-f')" = 00000000-0000-0000-0000-000000000000 ] || fail "$pname is not W1's GUID"
echo "LUN 0: $DEV; $pname userdata ($(date -u '+%F %T UTC'), $(uname -r), boot $(cat /proc/sys/kernel/random/boot_id))"
h() {   # NAME FIRST COUNT (4096-byte blocks of LUN 0; read in MiB when both are whole MiB)
	local s bs=4096 skip=$2 count=$3
	if [ $(($2 % 256)) = 0 ] && [ $(($3 % 256)) = 0 ]; then bs=1M; skip=$(($2 / 256)); count=$(($3 / 256)); fi
	s=$(sudo -n dd if="$DEV" bs=$bs skip=$skip count=$count iflag=direct status=none | sha256sum | cut -d' ' -f1) ||
		fail "dd of $2+$3 failed"
	echo "sha256 A $1 $2+$3: $s"
}
A=$( { h gpt-head 0 6; h gpt-tail 61853691 5; h userdata-head 36683776 8903936; h userdata-tail 61853184 251; } ) ||
	fail "an A region could not be read"
echo "$A"
echo "outside: $(printf '%s\n' "$A" | sha256sum | cut -d' ' -f1)"
for q in /sys/block/$dname/$dname*; do
	n=$(basename "$q")
	label=$(sed -n 's/^PARTNAME=//p' "$q/uevent")
	case "$label" in ''|fedora|userdata) continue;; esac
	s=$(sudo -n dd if="/dev/$n" bs=1M iflag=direct status=none | sha256sum | cut -d' ' -f1) || fail "dd of $n failed"
	echo "sha256 B $label (/dev/$n, $(($(cat "$q/size") / 8)) blocks): $s"
done
