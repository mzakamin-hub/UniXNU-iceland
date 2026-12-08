#!/bin/bash
# install-7.6k e03 (K4T lane, 08 Dec 2026): install7-6/scripts/e03-mk-slots76.sh d803e48b with the 7.6k paths. From the built
# image private/install-s0/install-7.6k it makes, in private/install-s0/install7-6k/scripts:
#   s4-slot-i76k-local.sh      the install-7.6k macos-boot write: RIMG ~/iceland-install/i761, PREV_SHA = 7.5 734291c3,
#                              yes word --owner-yes-install-7.6k, records -i76k
#   s4-slot-i76kback-local.sh  the rollback to 7.5: IMG private/install-s0/install-7.5/macos-boot.img 734291c3, RIMG
#                              ~/iceland-install/i750, PREV_SHA = the 7.6k image, yes word --owner-yes-rollback-7.5, records -i76kback
#   c76k-copy.sh               the image to the tablet's Linux home (~/iceland-install/i761); --dry = the PC-side checks only
# The template is 7.6's (--pc-check, one argument only, pinned step1 with BATT_MIN default 40 %, the ro-baseline compared
# with 7.5's record). Run here: bash -n, the refusals. NOTHING here reaches the tablet.
#   bash e03-mk-slots76k.sh <LINE sha256>
set -eu
B=${ICELAND_ROOT}/build
H=$B/private/install-s0/install7-6k
LSHA=${1:?LINE sha}
[ "$LSHA" = 64bdd7a305cb2c702d49e6cb0b6dee5e2c94eac157d055365fcaccde8f8434fa ] || { echo "the line is not 64bdd7a3"; exit 1; }
[ "$(sha256sum $H/install-7.6-args-tablet.toml | cut -d' ' -f1)" = $LSHA ] || { echo "$H/install-7.6-args-tablet.toml is not $LSHA"; exit 1; }
OUT=$B/private/install-s0/install-7.6k
P75=$B/private/install-s0/install-7.5
E=734291c36827bf26d057f75e32c283c4b40db2db72edac2ae3a47dcef0da869c   # 7.5 (installed): LOG 1002 "INSTALL 7.5 WRITTEN"
grep -q "^sha256 A macos-boot 36684032+131072: $E\$" $B/install-s0/s4/ro-baseline-after-s4-i750.txt || { echo "ro-baseline-after-s4-i750.txt does not hold 7.5 $E"; exit 1; }
[ "$(cut -d' ' -f1 $P75/macos-boot.img.sha256)" = $E ] && [ "$(sha256sum $P75/macos-boot.img | cut -d' ' -f1)" = $E ] || { echo "the PC 7.5 image is not $E"; exit 1; }
N=$(cut -d' ' -f1 $OUT/macos-boot.img.sha256)
[[ "$N" =~ ^[0-9a-f]{64}$ ]] && [ "$(sha256sum $OUT/macos-boot.img | cut -d' ' -f1)" = $N ] || { echo "no verified image in $OUT"; exit 1; }
[ "$N" != "$E" ] || { echo "the 7.6k image equals 7.5"; exit 1; }
I76=$(cut -d' ' -f1 $B/private/install-s0/install-7.6/macos-boot.img.sha256)
[ "$N" != "$I76" ] || { echo "the 7.6k image equals 7.6 $I76"; exit 1; }
ST5=$B/install-s0/install7-5/scripts/step1-macos-boot-local683-batt.sh
[ "$(sha256sum $ST5 | cut -d' ' -f1)" = dde8d529b920682d3b0ef6d6e609990d1197d864537e0af316cd018b53d7344b ] || { echo "step1 is not dde8d529"; exit 1; }
cp -p $ST5 $H/scripts/step1-macos-boot-local683-batt.sh
STSHA=$(sha256sum $H/scripts/step1-macos-boot-local683-batt.sh | cut -d' ' -f1)
grep -q '^BATT_MIN=${BATT_MIN:-40}' $H/scripts/step1-macos-boot-local683-batt.sh || { echo "step1's battery floor default is not 40 %"; exit 1; }
W=$H/scripts/s4-slot-i76k-local.sh; R=$H/scripts/s4-slot-i76kback-local.sh
python3 -I - "$W" "$R" "$N" "$E" "$LSHA" "$STSHA" <<'PY'
import sys
w, r, n, e, lsha, stsha = sys.argv[1:7]
T = r'''#!/bin/bash
# @NAME@ (K4T lane, 08 Dec 2026, made by private/install-s0/install7-6k/scripts/e03-mk-slots76k.sh from the 7.6 template
# install7-6/scripts/e03-mk-slots76.sh, itself from the 7.5 write of 05 Dec): @WHAT@. macos-boot ONLY (no app-a, no boot_b, no ESP, no U-Boot).
#   lock s4 -> outside v2 before (OUTSIDE_WANT, default 1de00653) -> step1 --dry-run (the range must hold @PREVNAME@ @PREVSHORT@)
#   -> step1 --i-have-the-owners-yes (seat belt lifted on userdata = sda15 only, re-armed ro=1 on every exit) -> outside v2
#   after (unchanged) -> ro-baseline (read only) COMPARED with the 7.5 record -> unlock.
# A failure before the write: unlock and stop. At or after the write, or a baseline difference: the lock is KEPT.
#   bash @NAME@ --pc-check            PC-side checks only (no ssh, no lock, nothing on the tablet)
#   bash @NAME@ @YES@     the write: ONLY with the owner's own yes for it
# Battery: step1's floor BATT_MIN (default 40 %).
set -u
MODE=${1:-}
[ $# -le 1 ] || { echo "REFUSED: one argument only (@YES@ or --pc-check)"; exit 9; }
case "$MODE" in
@YES@|--pc-check) ;;
*) echo "REFUSED: @WHAT@ needs the owner's yes for it as the first argument (@YES@); --pc-check runs the PC-side checks only"; exit 9;;
esac
S=${LEAD_DIR}
I=${ICELAND_ROOT}/build/install-s0
H=${ICELAND_ROOT}/build/private/install-s0/install7-6k
O=${ICELAND_ROOT}/build/runs/s8p/tablet
export IMG=@IMG@
export IMG_SHA256=@ISHA@
export RIMG='~/iceland-install/@RIMG@/macos-boot.img'   # the tablet's verified copy (@COPY@)
PREV_SHA=@PREV@   # @PREVNAME@: what the range must hold now
ARGS=@ARGS@
ARGSSHA=@ARGSSHA@
STEP1=$H/scripts/step1-macos-boot-local683-batt.sh
STEP1SHA=@STSHA@
BASE=$I/s4/ro-baseline-after-s4-i750.txt   # 7.5's record (05 Dec 19:40): every range but macos-boot must stay as it
OUTW=${OUTSIDE_WANT:-1de00653}
pc_check() {
	local f got line il
	echo "== PC checks (@WHAT@; nothing reaches the tablet) $(date '+%F %T')"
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
	echo "PC CHECK PASS (@WHAT@): nothing was sent to the tablet"
}
pc_check || { echo "PC CHECK FAILED: nothing done"; exit 7; }
[ "$MODE" = --pc-check ] && exit 0
LOG=$I/s4/s4-slot-$(date +%Y%m%d-%H%M%S)-@TAG@.log
exec > >(tee -a $LOG) 2>&1
echo "== S4 slot (@WHAT@: macos-boot $IMG_SHA256; line @LSHORT@) $(date '+%F %T')"
[ -e ${ICELAND_ROOT}/build/runs/auto/TABLET-FIRST ] && pgrep -f 'auto-next|run-one' >/dev/null && { echo "the automated tablet queue runs: not now"; exit 8; }
touch $I/qemu/PAUSE
pgrep -f qemu-system-aarch64 >/dev/null && { echo "a QEMU guest runs: not now"; exit 8; }
bash $S/lead7/q7-s2.sh lock s4 || { echo "no tablet lock"; exit 6; }
stop_unlock() { echo "STOP before the write: $*"; bash $S/lead7/q7-s2.sh unlock s4; exit 1; }
bash $S/s8p_outside_v2.sh before-install-s4-@TAG@ | grep -E '^(outside|exit)'
grep -q "^outside: $OUTW" $O/outside-before-install-s4-@TAG@.txt || stop_unlock "outside v2 before is not $OUTW"
echo "== dry run"
DRYLOG=$(mktemp /tmp/s4-@TAG@-dry.XXXXXX)
bash $STEP1 --dry-run 2>&1 | tee $DRYLOG; rc=${PIPESTATUS[0]}
[ $rc = 0 ] || { rm -f $DRYLOG; stop_unlock "dry run exit $rc"; }
grep -q "^pre-write sha256 $PREV_SHA " $DRYLOG || { rm -f $DRYLOG; stop_unlock "the range does not hold @PREVNAME@'s $PREV_SHA: tell the owner"; }
rm -f $DRYLOG
echo "pre-write: @PREVNAME@ $PREV_SHA (what the range held)"
echo "== THE WRITE"
bash $STEP1 --i-have-the-owners-yes; rc=$?
echo "== write exit $rc"
[ $rc = 0 ] || { echo "STOP AFTER/AT THE WRITE (exit $rc): the lock stays; tell the orchestrator"; exit 2; }
bash $S/s8p_outside_v2.sh after-install-s4-@TAG@ | grep -E '^(outside|exit)'
grep -q "^outside: $OUTW" $O/outside-after-install-s4-@TAG@.txt || { echo "STOP: outside v2 changed by the write: the lock stays"; exit 3; }
echo "== ro-baseline (read only), compared with 7.5's record $BASE"
RB=$I/s4/ro-baseline-after-s4-@TAG@.txt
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
echo "== S4 done (@WHAT@: macos-boot $IMG_SHA256; line @LSHORT@) $(date '+%F %T')"
echo "@AFTER@"
'''
H = '${ICELAND_ROOT}/build/private/install-s0/install7-6k'
def make(dst, back):
    d = dict(
        NAME='s4-slot-i76kback-local.sh' if back else 's4-slot-i76k-local.sh',
        WHAT='the rollback to install-7.5' if back else 'the install-7.6k write',
        YES='--owner-yes-rollback-7.5' if back else '--owner-yes-install-7.6k',
        IMG='${ICELAND_ROOT}/build/private/install-s0/install-7.5/macos-boot.img' if back else '${ICELAND_ROOT}/build/private/install-s0/install-7.6k/macos-boot.img',
        ISHA=e if back else n,
        RIMG='i750' if back else 'i761',
        COPY='made by c75-copy.sh on 05 Dec (logs/p75-copy.txt); check it is still there before a rollback' if back else 'put there by install7-6k/scripts/c76k-copy.sh',
        PREV=n if back else e,
        PREVNAME='install-7.6k' if back else 'install-7.5',
        PREVSHORT=(n if back else e)[:8],
        ARGS='${ICELAND_ROOT}/build/install-s0/install7-5/install-7.5-args-tablet.toml' if back else H + '/install-7.6-args-tablet.toml',
        ARGSSHA='b4bd0ff2e2a2c58cc2463d8e78316dc2dac482326c7a7a7e653e52a93815b2dc' if back else lsha,
        LSHORT='b4bd0ff2' if back else lsha[:8],
        STSHA=stsha,
        TAG='i76kback' if back else 'i76k',
        AFTER=('BACK ON 7.5 (734291c3). To return to 7.6k (a new owner yes): bash ' + H + '/scripts/s4-slot-i76k-local.sh --owner-yes-install-7.6k' if back else
               'ROLLBACK (a new owner yes): OUTSIDE_WANT=1de00653 bash ' + H + '/scripts/s4-slot-i76kback-local.sh --owner-yes-rollback-7.5 (7.5 734291c3 from ~/iceland-install/i750)'),
    )
    s = T
    for k, v in d.items():
        s = s.replace('@%s@' % k, v)
    assert '@' not in s.replace('$@', '').replace('"$@"', ''), [l for l in s.splitlines() if '@' in l][:3]
    open(dst, 'w').write(s)
make(w, False)
make(r, True)
PY
chmod 700 $W $R
# c76k-copy.sh: install7-6/scripts/c76-copy.sh c90b9e4d with the 7.6k paths and a --dry mode (the PC-side checks only)
cat > $H/scripts/c76k-copy.sh <<'CP'
#!/bin/bash
# install-7.6k c76k-copy (K4T lane, 08 Dec 2026, from install7-6/scripts/c76-copy.sh). The 7.6k image to the tablet (Linux side)
# as the slot script's verified copy: macos-boot.img.zst -> ~/iceland-install/i761/, unpacked there, sha256 there = the PC image's.
# A plain file copy into the Linux home: NO partition write, no sudo. NOT RUN by the lane: the orchestrator runs it.
#   bash c76k-copy.sh --dry               the PC-side checks only (no ssh, nothing reaches the tablet)
#   bash c76k-copy.sh [record file]       the copy (default record: private/install-s0/install7-6k/logs/p76k-copy.txt)
set -euo pipefail
B=${ICELAND_ROOT}/build
OUT=$B/private/install-s0/install-7.6k
DRY=0; [ "${1:-}" = --dry ] && { DRY=1; shift; }
REC=${1:-$B/private/install-s0/install7-6k/logs/p76k-copy.txt}
RD='iceland-install/i761'                      # under the tablet user's home; the slot script's RIMG is ~/$RD/macos-boot.img
SSH=(ssh -o BatchMode=yes -o ConnectTimeout=8 tablet)
N=$(cut -d' ' -f1 $OUT/macos-boot.img.sha256)
[[ "$N" =~ ^[0-9a-f]{64}$ ]] || { echo "no image pin in $OUT"; exit 1; }
grep -q "^export IMG_SHA256=$N\$" $B/private/install-s0/install7-6k/scripts/s4-slot-i76k-local.sh || { echo "the slot script does not write $N"; exit 1; }
[ "$(sha256sum $OUT/macos-boot.img | cut -d' ' -f1)" = $N ] || { echo "the PC image is not $N"; exit 1; }
Z=$OUT/macos-boot.img.zst
[ "$(sha256sum $Z | cut -d' ' -f1)" = "$(cut -d' ' -f1 $Z.sha256)" ] || { echo "the zst is not its recorded sha256"; exit 1; }
[ "$(zstd -dc $Z | sha256sum | cut -d' ' -f1)" = $N ] || { echo "the zst does not unpack to $N"; exit 1; }
if [ $DRY = 1 ]; then
	echo "COPY DRY PASS: $Z ($(stat -c %s $Z) B, sha256 $(cut -c1-16 $Z.sha256)) unpacks to $N = the slot script's IMG_SHA256; would go to tablet:~/$RD (record $REC); nothing sent"
	exit 0
fi
echo "== c76k-copy $(date '+%F %T'): $Z ($(stat -c %s $Z) B) -> tablet:~/$RD (image $N)"
"${SSH[@]}" "command -v zstd >/dev/null && mkdir -p ~/$RD && df -BM --output=avail ~/$RD | tail -1" | tee /dev/stderr | grep -q '[0-9]M' || { echo "no zstd on the tablet, or no folder"; exit 1; }
scp -o BatchMode=yes -o ConnectTimeout=8 $Z tablet:$RD/macos-boot.img.zst
GOT=$("${SSH[@]}" "cd ~/$RD && zstd -d -f -q macos-boot.img.zst -o macos-boot.img && stat -c %s macos-boot.img && sha256sum macos-boot.img")
echo "$GOT"
echo "$GOT" | sed -n 1p | grep -qx 536870912 || { echo "the tablet copy is not 536870912 B"; exit 1; }
echo "$GOT" | sed -n 2p | grep -q "^$N  macos-boot.img\$" || { echo "the tablet copy is NOT $N: do not write"; exit 1; }
mkdir -p "$(dirname "$REC")"; echo "$GOT" | sed -n 2p > "$REC"
echo "COPY PASS: tablet ~/$RD/macos-boot.img = $N (record $REC)"
CP
chmod 700 $H/scripts/c76k-copy.sh
bash -n $H/scripts/c76k-copy.sh
for f in $W $R; do
  bash -n $f || { echo "bash -n failed: $f"; exit 1; }
  set +e; out=$(bash $f 2>&1); rc=$?; set -e
  [ $rc = 9 ] && echo "$out" | grep -q '^REFUSED: ' || { echo "$f did not refuse without the yes word (exit $rc)"; exit 1; }
  echo "$(basename $f): bash -n OK; no argument: exit $rc: $out"
  for bad in --owner-yes --owner-yes-install-7.6; do
    set +e; out=$(bash $f $bad 2>&1); rc=$?; set -e
    [ $rc = 9 ] || { echo "$f accepted a wrong yes word $bad (exit $rc)"; exit 1; }
    echo "$(basename $f): wrong word $bad: exit $rc"
  done
  set +e; out=$(bash $f --pc-check extra 2>&1); rc=$?; set -e
  [ $rc = 9 ] || { echo "$f accepted two arguments (exit $rc)"; exit 1; }
  echo "$(basename $f): two arguments: exit $rc"
done
sha256sum $W $R $H/scripts/c76k-copy.sh $H/scripts/step1-macos-boot-local683-batt.sh | awk '{print substr($1,1,16), $2}'
echo "written: IMG $N over PREV $E (i76k, tablet copy i761); rollback IMG $E over PREV $N (i76kback). PC checks: bash <script> --pc-check"
