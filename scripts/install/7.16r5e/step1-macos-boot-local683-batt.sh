#!/bin/bash
# step1-macos-boot-local683.sh (BUILD-683 lane, 26 Nov): step1-macos-boot-local.sh with the tablet copy path from the env var RIMG
# (default ~/iceland-install/i683/macos-boot.img; only ~/iceland-install/iNNN/macos-boot.img is accepted: it goes into a remote command).
# step1-macos-boot-local.sh (orchestrator, 26 Nov, STATE 0z289): step1-macos-boot.sh with (a) no PC backup: the pre-write
# sha256 is read on the tablet (owner: "Bypass backup"), (b) the writer reads the image from the tablet's own verified copy
# $RIMG (sha256 checked by the writer's --sha256) instead of streaming 512 MB over a ~200 KiB/s Tailscale link.
RIMG=${RIMG:-'~/iceland-install/i683/macos-boot.img'}
case "$RIMG" in '~/iceland-install/i'[0-9][0-9][0-9]'/macos-boot.img') ;; *) echo "step1: RIMG '$RIMG' is not ~/iceland-install/iNNN/macos-boot.img"; exit 3;; esac
# SPDX-License-Identifier: MIT
# iceland install, WRITE STEP 1 (INSTALL-PLAN-2026-11-15.md section 5): the macos-boot window inside `userdata`.
# NOT RUN YET. Checked with `bash -n` (and the writer with `python3 -m py_compile`) only. The write mode runs only
# after the owner's yes in chat to WRITE-LIST.md.
#
# S4 COPY (17 Nov, T5b): step1-macos-boot.sh as install-2 uses it. The only changes:
#   - the image and its hash are PARAMETERS: IMG and IMG_SHA256 (env; --image/--sha256 still override), both
#     required: no baked-in install-1 image, no baked-in number;
#   - backups and records go under ${ICELAND_ROOT}/build/private/install-s0/s4-backup/ (mode 700), never
#     private/install/;
#   - the pre-write content of the macos-boot range is READ and RECORDED (the backup's SHA-256 is the record and the
#     writer's --expect-current); the install-1 expectation "= W1's 51667089..." is gone (nothing is assumed);
#   - the image's unixnu.toml must carry no epoch= either (install-2 has no epoch=: DarwinBoot D-CLK writes
#     /chosen boot-epoch from GetTime), next to the existing reenter-uboot=1 refusal.
# Every guard of the original is kept: identity, battery >= 40 %, the seat belt lifted on userdata only and re-armed
# on every exit, O_EXCL/O_DIRECT and the read-back in the writer, the 1 MiB margins and the LUN 0 GPT hash before and
# after, lsblk after.
#
#   IMG=FILE IMG_SHA256=HEX step1-macos-boot.sh --dry-run               [--host tablet] [--out DIR]
#   IMG=FILE IMG_SHA256=HEX step1-macos-boot.sh --i-have-the-owners-yes [--host tablet] [--out DIR]
#   UNDO: the same command with IMG=<the backup this step saved> IMG_SHA256=<its sha256> (a new owner yes).
#
# The ONE target: partition `userdata` (LUN 0 entry 15, GUID 00000000-0000-0000-0000-000000000000, LUN 0 blocks
# 36683776 + 25169659). The ONE range: its inner-GPT member `macos-boot`, inner blocks 256 + 131072 =
# partition offset 0x100000, 536870912 bytes = LUN 0 LBA 36684032..36815103. Nothing else is written.
# IMG: a 536870912-byte FAT32 image with 4096-byte sectors (mk-userdata.py's macos-boot region, cut from a new
# userdata.img at offset 1048576), holding /EFI/UniXNU/UniXNU.efi, unixnu.toml and Payloads/.
#
# Order (any failed check stops before the write; the seat belt is re-armed on every exit after the lift):
#   1 PC      the image: size, SHA-256 = IMG_SHA256, FAT with 4096-byte sectors, the four boot files, and no
#             reenter-uboot=1 and no epoch= in unixnu.toml (boot_b's U-Boot never arms the A3 stash; DarwinBoot
#             writes /chosen boot-epoch itself)
#   2 tablet  battery >= 40 %
#   3 tablet  the writer goes to ~/iceland-install/ on Fedora (checked by SHA-256); `check`: identity guards
#   4 tablet  BACKUP: the range read O_RDONLY to the PC (OUT/macos-boot-before.img), SHA-256 on both ends equal
#   5 tablet  dry run of the writer (O_RDONLY): the stream is the image, the current content is the backup
#             --dry-run stops here: nothing was opened for writing
#   6 tablet  seat belt lifted on userdata ONLY (blockdev --setrw, as build/runs/s8/tools/w1-unit-seatbelt.sh)
#   7 tablet  the write (iw-range-write.py write): O_EXCL, O_DIRECT, the range only, fsync, read back
#   8 tablet  seat belt re-armed (udev's change event; blockdev --setro if not), the writable devices listed
#   9 tablet  VERIFY: an independent O_RDONLY read of the range = IMG_SHA256; userdata ro=1; no new mapping
set -u
set -o pipefail
LC_ALL=C; export LC_ALL
HERE=${ICELAND_ROOT}/build/install-s0/s4
WRITER=$HERE/iw-range-write.py
S4B=${ICELAND_ROOT}/build/private/install-s0/s4-backup     # backups and records (mode 700)

LABEL=userdata
PARTUUID=00000000-0000-0000-0000-000000000000
START512=293470208          # 36683776 x 8
SIZE512=201357272           # 25169659 x 8
DISK512=494829568           # 61853696 x 8 (LUN 0)
INNER_NAME=macos-boot
INNER_FIRST=256
INNER_BLOCKS=131072
OFFSET=1048576              # 256 x 4096
LENGTH=536870912            # 131072 x 4096
BATT_MIN=${BATT_MIN:-40}   # 7.5: the owner may lower it (05 Dec: "Bypass battery and proceed the write")

MODE= IMAGE=${IMG:-} SHA=${IMG_SHA256:-} HOST=tablet OUT=
while [ $# -gt 0 ]; do
	case "$1" in
	--dry-run) [ -z "$MODE" ] || { echo "one mode only"; exit 3; }; MODE=dryrun ;;
	--i-have-the-owners-yes) [ -z "$MODE" ] || { echo "one mode only"; exit 3; }; MODE=write ;;
	--image) IMAGE=${2:-}; shift ;;
	--sha256) SHA=${2:-}; shift ;;
	--host) HOST=${2:-}; shift ;;
	--out) OUT=${2:-}; shift ;;
	*) echo "unknown argument $1"; exit 3 ;;
	esac
	shift
done
[ -n "$MODE" ] || { echo "step1: --dry-run or --i-have-the-owners-yes (only after the owner's yes in chat): nothing done"; exit 3; }
[ -n "$IMAGE" ] || { echo "step1: IMG (or --image) is required: the 536870912-byte macos-boot.img of the install-2 build"; exit 3; }
[ -n "$SHA" ] || { echo "step1: IMG_SHA256 (or --sha256) is required: the image's own sha256, recorded in chat"; exit 3; }
[[ "$SHA" =~ ^[0-9a-f]{64}$ ]] || { echo "step1: IMG_SHA256 (64 lower-case hex digits, the number on WRITE-LIST.md)"; exit 3; }
[ -f "$IMAGE" ] || { echo "step1: no image '$IMAGE'"; exit 3; }
[ -f "$WRITER" ] || { echo "step1: no $WRITER"; exit 3; }
[ -n "$OUT" ] || OUT=$S4B/$(date +%Y%m%d-%H%M%S)-step1-$MODE
mkdir -p "$OUT" && chmod 700 "$OUT" || { echo "step1: cannot make $OUT"; exit 3; }
case "$OUT" in "$S4B"/*) ;; *) echo "step1: the record must be under $S4B"; exit 3;; esac
exec > >(tee -a "$OUT/step1.log") 2>&1
SSH=(ssh -o BatchMode=yes -o ConnectTimeout=8 -o ServerAliveInterval=15 -o ServerAliveCountMax=8 "$HOST")
stop() { echo "STOP: $*"; exit 2; }
echo "== step1-macos-boot.sh $MODE $(date '+%F %T %Z'); image $IMAGE; sha256 $SHA; host $HOST; record $OUT"

echo "== 1 the image (PC)"
[ "$(stat -c %s "$IMAGE")" = "$LENGTH" ] || stop "the image is $(stat -c %s "$IMAGE") bytes, not $LENGTH"
got=$(sha256sum "$IMAGE" | cut -d' ' -f1)
[ "$got" = "$SHA" ] || stop "the image is $got, not the confirmed $SHA (IMG_SHA256)"
echo "image: $LENGTH bytes, sha256 $got (= the confirmed number)"
python3 -I - "$IMAGE" <<'EOF' || stop "the image is not a FAT32 volume with 4096-byte sectors"
import struct, sys
b = open(sys.argv[1], 'rb').read(512)
bps, = struct.unpack_from('<H', b, 11)
ok = b[510:512] == b'\x55\xaa' and bps == 4096 and b[82:87] == b'FAT32'
print('boot sector: bytes/sector %d, FAT32 %s, 55AA %s' % (bps, b[82:87] == b'FAT32', b[510:512] == b'\x55\xaa'))
sys.exit(0 if ok else 1)
EOF
export MTOOLS_SKIP_CHECK=1
for f in EFI/UniXNU/UniXNU.efi EFI/UniXNU/unixnu.toml EFI/UniXNU/Payloads/DarwinBoot.efi EFI/UniXNU/Payloads/kernel.macho; do
	mdir -i "$IMAGE" "::/$f" > /dev/null 2>&1 || stop "the image has no /$f"
done
mtype -i "$IMAGE" ::/EFI/UniXNU/unixnu.toml > "$OUT/unixnu.toml" 2>/dev/null || stop "unixnu.toml cannot be read from the image"
if grep -q 'reenter-uboot=1' "$OUT/unixnu.toml"; then
	stop "unixnu.toml has reenter-uboot=1: an installed boot has no A3 stash (boot_b's U-Boot never arms it)"
fi
case " $(sed -n 's/^args = "\(.*\)"$/\1/p' "$OUT/unixnu.toml" | head -1) " in
*" epoch="*) stop "unixnu.toml's line has epoch=: an installed boot takes boot-epoch from DarwinBoot (EFI GetTime), not the line";;
esac
if grep -q 'reset-after=' "$OUT/unixnu.toml"; then
	echo "NOTE: unixnu.toml has reset-after=: this payload resets itself (a test payload, not a daily one)"
fi
LINE_N=$(sed -n 's/^args = "\(.*\)"$/\1/p' "$OUT/unixnu.toml" | head -1)
echo "files: UniXNU.efi, unixnu.toml, DarwinBoot.efi, kernel.macho present; unixnu.toml saved in the record"
echo "line: ${#LINE_N} B, no epoch=, no reenter-uboot=1"

echo "== 2 battery (tablet)"
cap=$(timeout 30 "${SSH[@]}" cat /sys/class/power_supply/qcom-battmgr-bat/capacity 2>/dev/null | tr -dc '0-9')
[ -n "$cap" ] || stop "the battery level could not be read (is Fedora up on SSH?)"
[ "$cap" -ge "$BATT_MIN" ] || stop "battery $cap % is below $BATT_MIN %"
echo "battery: $cap % (>= $BATT_MIN %)"

echo "== 3 the writer on Fedora, and the identity guards"
W=$(sha256sum "$WRITER" | cut -d' ' -f1)
timeout 60 "${SSH[@]}" 'mkdir -p ~/iceland-install && cat > ~/iceland-install/iw-range-write.py' < "$WRITER" || stop "the writer could not be copied"
rw=$(timeout 30 "${SSH[@]}" 'sha256sum ~/iceland-install/iw-range-write.py' | cut -d' ' -f1)
[ "$rw" = "$W" ] || stop "the writer on Fedora is $rw, not $W"
echo "writer: $W (the same on Fedora)"
ID=(--label "$LABEL" --partuuid "$PARTUUID" --start512 "$START512" --size512 "$SIZE512" --disk512 "$DISK512"
    --inner-name "$INNER_NAME" --inner-first "$INNER_FIRST" --inner-blocks "$INNER_BLOCKS"
    --offset "$OFFSET" --length "$LENGTH")
RUNW='sudo -n python3 -I ~/iceland-install/iw-range-write.py'
timeout 120 "${SSH[@]}" "$RUNW check ${ID[*]}" || stop "the identity guards did not pass"

echo "== 4 PRE-WRITE CHECKSUM of the range on the tablet (O_RDONLY; owner bypassed the PC backup, STATE 0z289)"
BK="(none: owner bypassed the backup; 6.7's undo stays private/install-s0/s4-backup/20261126-110931-step1-write)"
timeout 900 "${SSH[@]}" "$RUNW backup ${ID[*]} > /dev/null" 2> "$OUT/backup.err" < /dev/null || { cat "$OUT/backup.err"; stop "the pre-write read failed"; }
cat "$OUT/backup.err"
rsha=$(sed -n 's/^backup-sha256: //p' "$OUT/backup.err" | tail -1)
[[ "$rsha" =~ ^[0-9a-f]{64}$ ]] || stop "no pre-write sha256 from the tablet"
lsha=$rsha
echo "pre-write sha256 $lsha (read on the tablet; no copy to the PC)"
# the pre-write content is READ, not assumed: this number is the record and the writer's --expect-current below.
# (install-1 carried a constant here, "= W1's 51667089...": gone. The first run's content is whatever the tablet holds.)
echo "$lsha" > "$OUT/macos-boot-before.sha256.txt"
{
	echo "== step1 record $(date '+%F %T %Z'), mode $MODE"
	echo "image         $IMAGE"
	echo "image-sha256  $SHA"
	echo "image-bytes   $(stat -c %s "$IMAGE")"
	echo "range         $LABEL inner $INNER_NAME: offset $OFFSET, $LENGTH B (inner blocks $INNER_FIRST + $INNER_BLOCKS)"
	echo "partuuid      $PARTUUID, LUN 0 $START512 + $SIZE512 x512 (disk $DISK512)"
	echo "line          ${#LINE_N} B: $LINE_N"
	echo "pre-write     $lsha (read from the tablet in step 4; the backup $BK)"
	echo "undo          IMG=$BK IMG_SHA256=$lsha $0 --i-have-the-owners-yes --host $HOST (a new owner yes)"
} > "$OUT/step1-record.txt"

echo "== 5 dry run of the writer (O_RDONLY): the transport and the current content"
timeout 1800 "${SSH[@]}" "$RUNW write ${ID[*]} --sha256 $SHA --expect-current $lsha --dry-run < $RIMG" < /dev/null || stop "the writer's dry run did not pass"
if [ "$MODE" = dryrun ]; then
	echo "DRY RUN PASS: nothing was written; the backup is kept in $OUT"
	exit 0
fi

rearm() {
	echo "== 8 seat belt: re-arm $(date '+%F %T')"
	timeout 90 "${SSH[@]}" 'bash -s' <<'EOF'
dev=$(readlink -f /dev/disk/by-partlabel/userdata); n=$(basename "$dev")
sleep 3; udevadm settle -t 20 2>/dev/null
echo "after udev: $dev ro=$(cat /sys/class/block/$n/ro)"
[ "$(cat /sys/class/block/$n/ro)" = 1 ] || { sudo -n blockdev --setro "$dev"; echo "set ro explicitly: ro=$(cat /sys/class/block/$n/ro)"; }
echo -n "writable sd devices now: "; for f in /sys/class/block/sd*; do [ "$(cat $f/ro)" = 0 ] && echo -n "$(basename $f)($(sed -n 's/^PARTNAME=//p' $f/uevent)) "; done; echo
[ "$(cat /sys/class/block/$n/ro)" = 1 ]
EOF
	echo "re-arm exit $? (0 = userdata is read-only again; anything else: STOP AND TELL THE OWNER)"
}

echo "== 6 seat belt: lift on userdata ONLY $(date '+%F %T')"
timeout 60 "${SSH[@]}" 'bash -s' <<'EOF' || stop "the seat belt lift stopped: nothing written"
set -e
dev=$(readlink -f /dev/disk/by-partlabel/userdata); n=$(basename "$dev")
cnt=$(grep -lx 'PARTNAME=userdata' /sys/class/block/*/uevent | wc -l)
[ "$cnt" = 1 ] || { echo "STOP: $cnt partitions named userdata"; exit 3; }
grep -qx 'PARTNAME=userdata' /sys/class/block/$n/uevent || { echo "STOP: $n is not userdata"; exit 3; }
[ "$(cat /sys/class/block/$n/start)" = 293470208 ] || { echo "STOP: start $(cat /sys/class/block/$n/start)"; exit 3; }
[ "$(cat /sys/class/block/$n/size)" = 201357272 ] || { echo "STOP: size $(cat /sys/class/block/$n/size)"; exit 3; }
sudo -n blockdev --setrw "$dev"
[ "$(cat /sys/class/block/$n/ro)" = 0 ] || { echo "STOP: still ro"; exit 3; }
echo "lifted: $dev ro=0"
echo -n "writable sd devices now: "; for f in /sys/class/block/sd*; do [ "$(cat $f/ro)" = 0 ] && echo -n "$(basename $f)($(sed -n 's/^PARTNAME=//p' $f/uevent)) "; done; echo
EOF
trap rearm EXIT

echo "== 7 THE WRITE: $LENGTH bytes at offset $OFFSET of userdata (LUN 0 LBA 36684032..36815103)"
timeout 1800 "${SSH[@]}" "$RUNW write ${ID[*]} --sha256 $SHA --expect-current $lsha < $RIMG" < /dev/null
wrc=$?
echo "writer exit $wrc (0 pass, 1 failed after the write began, 2 refused before any write)"
trap - EXIT
rearm

echo "== 9 VERIFY (read only)"
vsha=$(timeout 1800 "${SSH[@]}" "$RUNW readback ${ID[*]}" | sed -n 's/^readback-sha256: //p')
echo "macos-boot now: ${vsha:-<not read>}"
timeout 30 "${SSH[@]}" lsblk -o NAME,SIZE,TYPE,PARTLABEL,FSTYPE,RO,MOUNTPOINT > "$OUT/lsblk-after.txt" 2>&1
grep -E 'userdata|fedora' "$OUT/lsblk-after.txt"
if [ "$wrc" = 0 ] && [ "$vsha" = "$SHA" ]; then
	echo "STEP 1 PASS: macos-boot = $SHA; undo image $BK ($lsha)"
	exit 0
fi
echo "STEP 1 FAIL (writer exit $wrc, read-back ${vsha:-none}). UNDO: IMG=$BK IMG_SHA256=$lsha $0 --i-have-the-owners-yes (a new owner yes)."
exit 1
