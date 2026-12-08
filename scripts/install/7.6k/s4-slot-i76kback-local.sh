#!/bin/bash
# s4-slot-i76kback-local.sh (K4T lane, 08 Dec 2026, made by private/install-s0/install7-6k/scripts/e03-mk-slots76k.sh from the 7.6 template
# install7-6/scripts/e03-mk-slots76.sh, itself from the 7.5 write of 05 Dec): the rollback to install-7.5. macos-boot ONLY (no app-a, no boot_b, no ESP, no U-Boot).
#   lock s4 -> outside v2 before (OUTSIDE_WANT, default 1de00653) -> step1 --dry-run (the range must hold install-7.6k 748715ce)
#   -> step1 --i-have-the-owners-yes (seat belt lifted on userdata = sda15 only, re-armed ro=1 on every exit) -> outside v2
#   after (unchanged) -> ro-baseline (read only) COMPARED with the 7.5 record -> unlock.
# A failure before the write: unlock and stop. At or after the write, or a baseline difference: the lock is KEPT.
#   bash s4-slot-i76kback-local.sh --pc-check            PC-side checks only (no ssh, no lock, nothing on the tablet)
#   bash s4-slot-i76kback-local.sh --owner-yes-rollback-7.5     the write: ONLY with the owner's own yes for it
# Battery: step1's floor BATT_MIN (default 40 %).
set -u
MODE=${1:-}
[ $# -le 1 ] || { echo "REFUSED: one argument only (--owner-yes-rollback-7.5 or --pc-check)"; exit 9; }
case "$MODE" in
--owner-yes-rollback-7.5|--pc-check) ;;
*) echo "REFUSED: the rollback to install-7.5 needs the owner's yes for it as the first argument (--owner-yes-rollback-7.5); --pc-check runs the PC-side checks only"; exit 9;;
esac
S=${LEAD_DIR}
I=${ICELAND_ROOT}/build/install-s0
H=${ICELAND_ROOT}/build/private/install-s0/install7-6k
O=${ICELAND_ROOT}/build/runs/s8p/tablet
export IMG=${ICELAND_ROOT}/build/private/install-s0/install-7.5/macos-boot.img
export IMG_SHA256=734291c36827bf26d057f75e32c283c4b40db2db72edac2ae3a47dcef0da869c
export RIMG='~/iceland-install/i750/macos-boot.img'   # the tablet's verified copy (made by c75-copy.sh on 05 Dec (logs/p75-copy.txt); check it is still there before a rollback)
PREV_SHA=748715ce7144df8ffac7e4d79d7632ca1da738983591d644965a944940a15f67   # install-7.6k: what the range must hold now
ARGS=${ICELAND_ROOT}/build/install-s0/install7-5/install-7.5-args-tablet.toml
ARGSSHA=b4bd0ff2e2a2c58cc2463d8e78316dc2dac482326c7a7a7e653e52a93815b2dc
STEP1=$H/scripts/step1-macos-boot-local683-batt.sh
STEP1SHA=dde8d529b920682d3b0ef6d6e609990d1197d864537e0af316cd018b53d7344b
BASE=$I/s4/ro-baseline-after-s4-i750.txt   # 7.5's record (05 Dec 19:40): every range but macos-boot must stay as it
OUTW=${OUTSIDE_WANT:-1de00653}
pc_check() {
	local f got line il
	echo "== PC checks (the rollback to install-7.5; nothing reaches the tablet) $(date '+%F %T')"
	[ -f "$IMG" ] || { echo "PC: no image $IMG"; return 1; }
	[ "$(stat -c %s "$IMG")" = 536870912 ] || { echo "PC: the image is not 536870912 B"; return 1; }
	got=$(sha256sum "$IMG" | cut -d' ' -f1)
	[ "$got" = "$IMG_SHA256" ] || { echo "PC: the image is $got, not $IMG_SHA256"; return 1; }
	echo "PC: image $IMG 536870912 B sha256 $got"
	python3 -I - "$IMG" <<'EOF' || { echo "PC: not FAT32 with 4096-byte sectors"; return 1; }
import struct, sys
b = open(sys.argv[1], 'rb').read(512)
sys.exit(0 if b[510:512] == b'\x55\xaa' and struct.unpack_from('<H', b, 11)[0] == 4096 and b[82:87] == b'FAT32' else 1)
EOF
	export MTOOLS_SKIP_CHECK=1
	for f in EFI/UniXNU/UniXNU.efi EFI/UniXNU/unixnu.toml EFI/UniXNU/Payloads/DarwinBoot.efi EFI/UniXNU/Payloads/kernel.macho \
		EFI/UniXNU/Payloads/kernel.macho.adt EFI/UniXNU/Payloads/kernel.macho.gpuaddon EFI/UniXNU/Payloads/kernel.macho.trustcache \
		EFI/UniXNU/Payloads/kernel.macho.vroot; do
		mdir -i "$IMG" "::/$f" > /dev/null 2>&1 || { echo "PC: the image has no /$f"; return 1; }
	done
	il=$(mtype -i "$IMG" ::/EFI/UniXNU/unixnu.toml | sed -n 's/^args = "\(.*\)"$/\1/p' | head -1)
	[ "$(sha256sum "$ARGS" | cut -d' ' -f1)" = "$ARGSSHA" ] || { echo "PC: the args file is not $ARGSSHA"; return 1; }
	line=$(python3 -I -c 'import sys, tomllib; print(" ".join(tomllib.load(open(sys.argv[1], "rb"))["payload"]["kernel_args"]))' "$ARGS")
	[ "$il" = "$line" ] || { echo "PC: the image's line is not the args file's"; return 1; }
	case " $il " in *" epoch="*|*" reenter-uboot="*|*" reset-after="*|*" icequiet="*|*" iceufs_trim="*) echo "PC: a run-only word on the line"; return 1;; esac
	[ ${#il} -le 952 ] || { echo "PC: the line is ${#il} B > 952"; return 1; }
	for w in icewl_root=8 iceautofix=1 iceidle_lock=0 icessh=1 icegpu=6 icegpu_persist=1 icegpu_metal=1 iceagx_client=1 gpu-addon=1 gpu-addon-daemons=1 exec-log=0 stderr-log=0 iceusb=1 native-source-storage=1 icebatt=6; do
		case " $il " in *" $w "*) ;; *) [ $w = icebatt=6 ] || { echo "PC: the line lacks $w"; return 1; };; esac
	done
	echo "PC: line ${#il} B = $ARGS ($ARGSSHA); no epoch / reenter-uboot / reset-after / icequiet / iceufs_trim; keep-words present"
	[ "$(sha256sum "$STEP1" | cut -d' ' -f1)" = "$STEP1SHA" ] || { echo "PC: step1 is not $STEP1SHA"; return 1; }
	grep -q '^BATT_MIN=${BATT_MIN:-40}' "$STEP1" || { echo "PC: step1's battery floor default is not 40 %"; return 1; }
	[ -f $I/s4/iw-range-write.py ] || { echo "PC: no $I/s4/iw-range-write.py"; return 1; }
	for f in $S/lead7/q7-s2.sh $S/s8p_outside_v2.sh $S/install-fable/ro-baseline.sh; do [ -f $f ] || { echo "PC: no helper $f"; return 1; }; done
	grep -q "^sha256 A macos-boot 36684032+131072: 734291c36827bf26d057f75e32c283c4b40db2db72edac2ae3a47dcef0da869c\$" "$BASE" || { echo "PC: $BASE is not 7.5's record"; return 1; }
	[ "$PREV_SHA" != "$IMG_SHA256" ] || { echo "PC: PREV = IMG"; return 1; }
	case "$RIMG" in '~/iceland-install/i'[0-9][0-9][0-9]'/macos-boot.img') ;; *) echo "PC: RIMG $RIMG"; return 1;; esac
	[[ "$OUTW" =~ ^[0-9a-f]{8}$ ]] || { echo "PC: OUTSIDE_WANT $OUTW"; return 1; }
	bash -n "$STEP1" && bash -n "$0" || { echo "PC: bash -n failed"; return 1; }
	echo "PC: step1 $STEP1SHA (BATT_MIN default 40 %), writer iw-range-write.py $(sha256sum $I/s4/iw-range-write.py | cut -c1-16), helpers present, base $BASE (7.5 734291c3), RIMG $RIMG, outside want $OUTW, prev $PREV_SHA"
	echo "PC CHECK PASS (the rollback to install-7.5): nothing was sent to the tablet"
}
pc_check || { echo "PC CHECK FAILED: nothing done"; exit 7; }
[ "$MODE" = --pc-check ] && exit 0
LOG=$I/s4/s4-slot-$(date +%Y%m%d-%H%M%S)-i76kback.log
exec > >(tee -a $LOG) 2>&1
echo "== S4 slot (the rollback to install-7.5: macos-boot $IMG_SHA256; line b4bd0ff2) $(date '+%F %T')"
[ -e ${ICELAND_ROOT}/build/runs/auto/TABLET-FIRST ] && pgrep -f 'auto-next|run-one' >/dev/null && { echo "the automated tablet queue runs: not now"; exit 8; }
touch $I/qemu/PAUSE
pgrep -f qemu-system-aarch64 >/dev/null && { echo "a QEMU guest runs: not now"; exit 8; }
bash $S/lead7/q7-s2.sh lock s4 || { echo "no tablet lock"; exit 6; }
stop_unlock() { echo "STOP before the write: $*"; bash $S/lead7/q7-s2.sh unlock s4; exit 1; }
bash $S/s8p_outside_v2.sh before-install-s4-i76kback | grep -E '^(outside|exit)'
grep -q "^outside: $OUTW" $O/outside-before-install-s4-i76kback.txt || stop_unlock "outside v2 before is not $OUTW"
echo "== dry run"
DRYLOG=$(mktemp /tmp/s4-i76kback-dry.XXXXXX)
bash $STEP1 --dry-run 2>&1 | tee $DRYLOG; rc=${PIPESTATUS[0]}
[ $rc = 0 ] || { rm -f $DRYLOG; stop_unlock "dry run exit $rc"; }
grep -q "^pre-write sha256 $PREV_SHA " $DRYLOG || { rm -f $DRYLOG; stop_unlock "the range does not hold install-7.6k's $PREV_SHA: tell the owner"; }
rm -f $DRYLOG
echo "pre-write: install-7.6k $PREV_SHA (what the range held)"
echo "== THE WRITE"
bash $STEP1 --i-have-the-owners-yes; rc=$?
echo "== write exit $rc"
[ $rc = 0 ] || { echo "STOP AFTER/AT THE WRITE (exit $rc): the lock stays; tell the orchestrator"; exit 2; }
bash $S/s8p_outside_v2.sh after-install-s4-i76kback | grep -E '^(outside|exit)'
grep -q "^outside: $OUTW" $O/outside-after-install-s4-i76kback.txt || { echo "STOP: outside v2 changed by the write: the lock stays"; exit 3; }
echo "== ro-baseline (read only), compared with 7.5's record $BASE"
RB=$I/s4/ro-baseline-after-s4-i76kback.txt
timeout 1500 ssh -o BatchMode=yes -o ConnectTimeout=8 tablet 'bash -s' < $S/install-fable/ro-baseline.sh > $RB 2>&1
grep -E '^(sha256 A|outside|boot_b|writable|STOP)' $RB | cut -c1-160
bad=0
for k in gpt-head gpt-tail ud-inner-gpt ud-rest userdata-tail; do
	a=$(grep "^sha256 A $k " "$BASE"); b=$(grep "^sha256 A $k " "$RB")
	[ -n "$a" ] && [ "$a" = "$b" ] && echo "same as 7.5: $k" || { echo "DIFFERS from 7.5: $k ($b)"; bad=1; }
done
for k in boot_b outside; do
	a=$(grep "^$k: " "$BASE"); b=$(grep "^$k: " "$RB")
	[ -n "$a" ] && [ "$a" = "$b" ] && echo "same as 7.5: $k" || { echo "DIFFERS from 7.5: $k ($b)"; bad=1; }
done
grep -q "^sha256 A macos-boot 36684032+131072: $IMG_SHA256\$" $RB && echo "macos-boot = $IMG_SHA256" || { echo "macos-boot is NOT $IMG_SHA256"; bad=1; }
grep -qx 'writable sd devices: sda() sda16(fedora) ' $RB && echo "writable: sda + sda16 only (sda15 userdata ro=1)" || { echo "writable devices are not sda + sda16 only: $(grep '^writable' $RB)"; bad=1; }
[ $bad = 0 ] || { echo "STOP: the read-only baseline differs from 7.5's beyond macos-boot: the lock stays; tell the owner"; exit 4; }
bash $S/lead7/q7-s2.sh unlock s4
rm -f $I/qemu/PAUSE
echo "== S4 done (the rollback to install-7.5: macos-boot $IMG_SHA256; line b4bd0ff2) $(date '+%F %T')"
echo "BACK ON 7.5 (734291c3). To return to 7.6k (a new owner yes): bash ${ICELAND_ROOT}/build/private/install-s0/install7-6k/scripts/s4-slot-i76k-local.sh --owner-yes-install-7.6k"
