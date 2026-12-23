# INST20 (23 Dec 2026): copy of runs/surv10g/inst19/kit/scripts/s4-slot-i790back-local.sh for install-7.20-sipoff; names/paths/pins by exact replacement (runs/surv10g/inst20/tools/mk720.py). Logic: the writer is pinned to 3824f29e; refuses while a placeholder is in it; launchd-disable=3 stays (it is what 7.18's own line has). Rollback 2 (reserve): from install-7.20-sipoff (the range must hold PREV_SHA below) to install-7.18-sipoff 804f397d (tablet copy ~/iceland-install/i789, line 585d06fb, kernel a59591f1).
# INST19 (22 Dec 2026): copy of runs/surv10g/inst18/kit/scripts/s4-slot-i789back-local.sh for install-7.19-sipoff; retargeted names/paths/pins only, checks unchanged (pc_check runs first: image size + sha256 before anything else). Rollback 1: from install-7.19-sipoff (the range must hold 80da43d8) to install-7.18-sipoff 804f397d (tablet copy ~/iceland-install/i789, line 585d06fb).
# INST18 (18 Dec 2026): copy of runs/surv10g/inst17r8/kit/scripts/s4-slot-i788back-local.sh for install-7.18-sipoff (kernel inst18w12b 2972d71e, W a59591f1, add-on allk-27w12 73cfdc0d / trustcache 437f9d97, line 585d06fb unchanged; tablet dir i789); retargeted names/paths/pins only, checks unchanged. Rollback 1: from install-7.18-sipoff (the range must hold 804f397d) to install-7.17r8-sipoff c95fcf83 (tablet copy ~/iceland-install/i788).
# INST17R8 (17 Dec 2026): copy of runs/surv10g/inst17r7/kit/scripts for install-7.17r8-sipoff (kernel inst17r8f fc71c99b, W 6685c6e8, add-on allk-26f 34e63d21 / trustcache 69d1b430, line 585d06fb unchanged; tablet dir i788); retargeted names/paths/pins only, checks unchanged.
# INST17R7 (17 Dec 2026): retargeted from runs/surv10g/inst17r6/kit/scripts by name/pin only (7.17r7 = kernel inst17r7d 65616575 W ad53a7e1, add-on allk-26c, line 585d06fb unchanged; image c95fcf83; PREV 0f00a260 = 7.16r6); checks unchanged.
# INST17R6 (17 Dec 2026): s4-slot-i788back-local.sh: rollback from install-7.17r8-sipoff (the range must hold c95fcf83) to install-7.16r6-sipoff 0f00a260 (tablet copy ~/iceland-install/i785); same checks as the r5e kit rollback script.

# INST17R5E (16 Dec 2026): copy of runs/surv10g/inst17r5d/kit/scripts for install-7.16r6-sipoff (kernel inst17r5e 0bb87668, W 1298792e, add-on allk-25r5, line 585d06fb unchanged, icewifi_rxbatch default 64); retargeted names/paths/pins only, checks unchanged; slot PREV_SHA install-7.16r3c-sipoff 87f48046; rollback target install-7.15 f9a73a60.
# INST17R5D (16 Dec 2026): copy of runs/surv10g/inst17r4/kit/scripts (the r4 kit) for install-7.16r6-sipoff (kernel inst17r5e 0bb87668, W 1298792e, driver object ath12k-r5 fe26fd51, add-on allk-25r5, line 585d06fb unchanged); retargeted names/paths/pins only, checks unchanged; the slot script expects the range to hold install-7.16r3c-sipoff 87f48046 (PREV_SHA); rollback target still install-7.15 f9a73a60.
# INST17R4 (16 Dec 2026): copy of runs/surv10g/inst17r3c/kit/scripts/s4-slot-i781back-local.sh for install-7.16r6-sipoff (variant B line 585d06fb unchanged: A + icecsr_fs=1; kernel inst17r5e 0bb87668, W 1298792e, driver object ath12k-r5 fe26fd51, add-on allk-25r5); retargeted names/paths/pins only, checks unchanged; rollback target still install-7.15 f9a73a60.
# INST17R3C (16 Dec 2026): variant B (install-7.16r6-sipoff: line 585d06fb = A + icecsr_fs=1, image 0f00a260, tablet dir i785), generated from s4-slot-i780back-local.sh (variant A) by renaming and re-pinning only; checks unchanged.
# INST17R3C (16 Dec 2026): copy of runs/surv10g/inst17r3b/kit/scripts/s4-slot-i779back-local.sh for install-7.16r6-sipoff (variant A, line 537a4d06 = SIP fs on; kernel inst17r5e 0bb87668, W 1298792e, image 0f00a260, add-on allk-25r5); retargeted names/paths/pins only, checks unchanged; rollback target still install-7.15 f9a73a60.
# INST17R3B (16 Dec 2026): copy of runs/surv10g/inst17r3/kit/scripts/s4-slot-i778back-local.sh for install-7.16r6-sipoff (kernel inst17r5e 0bb87668, W 1298792e, add-on allk-25r5); retargeted names/paths/pins only, checks unchanged; rollback target still install-7.15 f9a73a60.
# INST17R3 (16 Dec 2026): copy of runs/surv10g/inst17r2/kit/scripts/s4-slot-i777back-local.sh for install-7.16r6-sipoff (kernel inst17r5e 0bb87668, W 1298792e, add-on allk-25r5); retargeted names/paths/pins only, checks unchanged; rollback target still install-7.15 f9a73a60.
# INST17R2 (16 Dec 2026): copy of runs/surv10g/inst17r1/kit/scripts/s4-slot-i776back-local.sh: rollback from install-7.16r6-sipoff (the range must hold 0f00a260) to install-7.15 f9a73a60 (tablet copy i774).
# INST17R1 (16 Dec 2026): copy of runs/surv10g/inst17/kit/scripts/s4-slot-i775back-local.sh: rollback from install-7.16r1 (the range must hold 68bfcdb6) to install-7.15 f9a73a60 (tablet copy i774).
# INST17 (15 Dec 2026): made by runs/surv10g/inst17r1/kit/scripts/01-retarget716.py from runs/surv10g/inst16/kit/scripts/s4-slot-i774back-local.sh (the install-7.15 slot scripts): install-7.16r1 write over 7.15 (PREV f9a73a60), rollback to 7.15 f9a73a60 from the tablet copy i774. Every 7.15 safety check is kept; helpers read from kit/helpers (sha-pinned).
#!/bin/bash
# s4-slot-i791back718-local.sh (INST17, 15 Dec 2026, retargeted from the inst16 kit rollback script by 01-retarget716.py; its checks are the forward script's):
# the rollback to install-7.18-sipoff. macos-boot ONLY (no app-a, no boot_b, no ESP, no U-Boot). PC-prepared only.
#   lock s4 -> outside v2 before (OUTSIDE_WANT, default 1de00653) -> the tablet copy RIMG's sha256 = IMG_SHA256 (else stop)
#   -> step1 --dry-run (the range must hold install-7.20-sipoff 3b864381f7d30ce0edbb07e4db561fb701d7db1d7c946c6d58cadc03991207b5) -> step1 --i-have-the-owners-yes (seat belt lifted on
#   userdata only, re-armed ro=1 on every exit; read back) -> outside v2 after (unchanged) -> ro-baseline (read only)
#   COMPARED with 7.9's record, line by line -> unlock.
# The comparison: every A line but macos-boot and the v1 "outside" / userdata-head (both contain macos-boot) must equal the
# record; ud-inner-gpt + macos-boot + ud-rest tile userdata-head exactly (offsets checked); the v1 "outside" is re-derived
# from the new record's own lines; the writable devices are the record's own LUN 0 disk (sda or sdb) + its 16 (fedora) only.
# A failure before the write: unlock and stop. At or after the write, or a baseline difference: the lock is KEPT.
# ssh eats stdin: run this script directly (bash s4-slot-i791back718-local.sh ...), never piped into bash; every ssh here has -n or < /dev/null.
#   bash s4-slot-i791back718-local.sh --pc-check            PC-side checks only (no ssh, no lock, nothing on the tablet)
#   bash s4-slot-i791back718-local.sh --owner-yes-rollback-7.18     the write: ONLY with the owner's own yes for it
# Battery: step1's floor BATT_MIN (default 40 %).
set -u
ph=0; grep -qE '@[A-Z0-9]+_SHA256@' "$0" || ph=$?; [ "$ph" = 1 ] || { echo "REFUSED: $0 still has an unfilled sha256 placeholder, or cannot be read (runs/surv10g/inst20/tools/fill720.sh fills them)"; exit 9; }
MODE=${1:-}
[ $# -le 1 ] || { echo "REFUSED: one argument only (--owner-yes-rollback-7.18 or --pc-check)"; exit 9; }
case "$MODE" in
--owner-yes-rollback-7.18|--pc-check) ;;
*) echo "REFUSED: the rollback to install-7.18-sipoff needs the owner's yes for it as the first argument (--owner-yes-rollback-7.18); --pc-check runs the PC-side checks only"; exit 9;;
esac
S=${ICELAND_ROOT}/build/runs/surv10g/inst20/kit/helpers   # INST17: durable copies (the Temp scratchpad was swept on 15 Dec); sha-pinned in pc_check
I=${ICELAND_ROOT}/build/install-s0
H=${ICELAND_ROOT}/build/runs/surv10g/inst20/kit
O=${ICELAND_ROOT}/build/runs/s8p/tablet
export IMG=${ICELAND_ROOT}/build/private/install-s0/install-7.18-sipoff/macos-boot.img
export IMG_SHA256=804f397d688261de3f0a5b6e8cce6ba6df2518fe2b4799df267c383a2414aeec
export RIMG='~/iceland-install/i789/macos-boot.img'   # the tablet's verified copy of 7.18 (made by the inst18 kit's c718-sipoff-copy.sh on 18 Dec, record p718-sipoff-copy.txt; its sha256 is read on the tablet before the write)
PREV_SHA=3b864381f7d30ce0edbb07e4db561fb701d7db1d7c946c6d58cadc03991207b5   # install-7.20-sipoff: what the range must hold now (install-7.20-sipoff)
ARGS=${ICELAND_ROOT}/build/runs/surv10g/inst20/kit/install-7.18-sipoff-args-tablet.toml
ARGSSHA=585d06fbd3941e7325d480b93a320a552aa8d4a397847474fbbdea88a2038bc6
STEP1=$H/scripts/step1-macos-boot-local683-batt.sh
STEP1SHA=dde8d529b920682d3b0ef6d6e609990d1197d864537e0af316cd018b53d7344b
BASE=$I/s4/ro-baseline-after-s4-i79.txt   # 7.9's record (09 Dec): every range but macos-boot must stay as it
BASEMB=6aa3e9844edcbf1542c4e527a70e78e63038d994c40245653f1ea3601a61904a
OUTW=${OUTSIDE_WANT:-1de00653}
pc_check() {
	local f got line il
	echo "== PC checks (the rollback to install-7.18-sipoff; nothing reaches the tablet) $(date '+%F %T')"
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
	case " $il " in *" epoch="*|*" reenter-uboot="*|*" reset-after="*|*" icequiet="*|*" iceufs_trim="*|*" icegpu_fixtest="*|*" icecpu_ddr="*)
		echo "PC: a run-only / test / SH0 word on the line"; return 1;; esac
	[ ${#il} -le 952 ] || { echo "PC: the line is ${#il} B > 952"; return 1; }
	for w in icewl_root=8 iceautofix=1 iceidle_lock=0 icessh=1 icegpu=6 icegpu_persist=1 icegpu_metal=1 iceagx_client=1 gpu-addon=1 gpu-addon-daemons=1 exec-log=0 stderr-log=0 iceusb=1 native-source-storage=1 icebatt=6; do
		case " $il " in *" $w "*) ;; *) [ $w = icebatt=6 ] || { echo "PC: the line lacks $w"; return 1; };; esac
	done
	echo "PC: line ${#il} B = $ARGS ($ARGSSHA); no epoch / reenter-uboot / reset-after / icequiet / iceufs_trim / icegpu_fixtest / icecpu_ddr; keep-words present"
	case " $il " in *" launchd-disable=3 "*) ;; *) echo "PC: the line has no launchd-disable=3 (install-7.18-sipoff: mode 3, as 7.9)"; return 1;; esac
	case " $il " in *" agx-nmone=1 "*) ;; *) echo "PC: the line has no agx-nmone=1 (install-7.15: the explicit NM-only pin, as 7.9)"; return 1;; esac
	case " $il " in *" launchd-disable=2 "*|*" icegpu_fixtest="*|*" icecpu_ddr="*|*" iceusbh="*|*" icedp_rate_try="*|*" icegpu_slumber="*|*" iceabi_pipe2="*|*" agx-nmone=0 "*|*" agx-nmv2="*) echo "PC: the line carries launchd-disable=2, icegpu_fixtest / icecpu_ddr, an iceusbh / icedp_rate_try word, GAIN8's off words icegpu_slumber / iceabi_pipe2, agx-nmone=0 or agx-nmv2"; return 1;; esac
	echo "PC: kernel.macho in the image: $(mtype -i "$IMG" ::/EFI/UniXNU/Payloads/kernel.macho | sha256sum | cut -d' ' -f1) (install-7.18-sipoff kernel W a59591f1 expected)"
	[ "$(sha256sum "$STEP1" | cut -d' ' -f1)" = "$STEP1SHA" ] || { echo "PC: step1 is not $STEP1SHA"; return 1; }
	grep -q '^BATT_MIN=${BATT_MIN:-40}' "$STEP1" || { echo "PC: step1's battery floor default is not 40 %"; return 1; }
	[ -f $I/s4/iw-range-write.py ] || { echo "PC: no $I/s4/iw-range-write.py"; return 1; }
	[ "$(sha256sum $I/s4/iw-range-write.py | cut -d' ' -f1)" = 3824f29e6444c8309d578d46197d8c1f973208629468c5554130e80207ea4f69 ] || { echo "PC: the writer iw-range-write.py is not 3824f29e6444c8309d578d46197d8c1f973208629468c5554130e80207ea4f69"; return 1; }
	for f in $S/lead7/q7-s2.sh $S/s8p_outside_v2.sh $S/install-fable/ro-baseline.sh; do [ -f $f ] || { echo "PC: no helper $f"; return 1; }; done
	for f in lead7/q7-s2.sh s8p_outside_v2.sh install-fable/ro-baseline.sh; do case "$f" in
		lead7/q7-s2.sh) want=1c8798a1ed7a6cd77cccfd7132167e3310fc1f5649354850549fe5a8da583c36;;
		s8p_outside_v2.sh) want=f0986c0a7551e14c49ac0633733e434d1800e59ac074939067c3f0d992fabbb0;;
		install-fable/ro-baseline.sh) want=41314a614e8776bcd1e0dfbd30c4bcf088de17b7361d2986322542b68073a5ce;;
	esac
		[ "$(sha256sum "$S/$f" | cut -d' ' -f1)" = "$want" ] || { echo "PC: helper $S/$f is not its pinned sha256 $want"; return 1; }; done
	echo "PC: helpers sha256-pinned (q7-s2.sh tablet lock, s8p_outside_v2.sh, ro-baseline.sh) in $S"
	grep -q "^sha256 A macos-boot 36684032+131072: $BASEMB\$" "$BASE" || { echo "PC: $BASE is not 7.9's record"; return 1; }
	for f in gpt-head gpt-tail ud-inner-gpt ud-rest userdata-tail; do grep -q "^sha256 A $f " "$BASE" || { echo "PC: $BASE has no $f line"; return 1; }; done
	grep -q '^boot_b: ' "$BASE" || { echo "PC: $BASE has no boot_b line"; return 1; }
	[ "$PREV_SHA" != "$IMG_SHA256" ] || { echo "PC: PREV = IMG"; return 1; }
	case "$RIMG" in '~/iceland-install/i'[0-9][0-9][0-9]'/macos-boot.img') ;; *) echo "PC: RIMG $RIMG"; return 1;; esac
	[[ "$OUTW" =~ ^[0-9a-f]{8}$ ]] || { echo "PC: OUTSIDE_WANT $OUTW"; return 1; }
	bash -n "$STEP1" && bash -n "$0" || { echo "PC: bash -n failed"; return 1; }
	echo "PC: step1 $STEP1SHA (BATT_MIN default 40 %), writer iw-range-write.py $(sha256sum $I/s4/iw-range-write.py | cut -c1-16), helpers present, base $BASE (7.9 6aa3e984), RIMG $RIMG, outside want $OUTW, prev $PREV_SHA"
	echo "PC CHECK PASS (the rollback to install-7.18-sipoff): nothing was sent to the tablet"
}
# rb_compare RECORD: the read-only baseline taken after the write, against $BASE (exit 0 = only macos-boot changed, to IMG)
rb_compare() {
	local rb=$1 bad=0 a b k L
	for k in gpt-head gpt-tail ud-inner-gpt ud-rest userdata-tail; do
		a=$(grep "^sha256 A $k " "$BASE"); b=$(grep "^sha256 A $k " "$rb")
		[ -n "$a" ] && [ "$a" = "$b" ] && echo "same as 7.9's record: $k" || { echo "DIFFERS from 7.9's record: $k ($b)"; bad=1; }
	done
	a=$(grep "^boot_b: " "$BASE"); b=$(grep "^boot_b: " "$rb")
	[ -n "$a" ] && [ "$a" = "$b" ] && echo "same as 7.9's record: boot_b" || { echo "DIFFERS from 7.9's record: boot_b ($b)"; bad=1; }
	# userdata-head 36683776+8903936 = ud-inner-gpt 36683776+256 + macos-boot 36684032+131072 + ud-rest 36815104+8772608 (tiles it)
	for k in 'ud-inner-gpt 36683776+256' 'macos-boot 36684032+131072' 'ud-rest 36815104+8772608' 'userdata-head 36683776+8903936' \
		'gpt-head 0+6' 'gpt-tail 61853691+5' 'userdata-tail 61853184+251'; do
		grep -q "^sha256 A $k: [0-9a-f]\{64\}\$" "$rb" || { echo "the record has no '$k' line"; bad=1; }   # BRE: '+' is literal
	done
	a=$(grep "^outside: " "$rb" | cut -d' ' -f2)
	b=$(for k in gpt-head gpt-tail userdata-head userdata-tail; do grep "^sha256 A $k " "$rb"; done | sha256sum | cut -d' ' -f1)
	[[ "$a" =~ ^[0-9a-f]{64}$ ]] && [ "$a" = "$b" ] && echo "v1 outside $a: = its own gpt-head + gpt-tail + userdata-head + userdata-tail (not compared with the record: userdata-head holds macos-boot)" || {
		echo "the v1 outside line ($a) is not its own four lines' hash ($b)"; bad=1; }
	grep -q "^sha256 A macos-boot 36684032+131072: $IMG_SHA256\$" "$rb" && echo "macos-boot = $IMG_SHA256" || { echo "macos-boot is NOT $IMG_SHA256"; bad=1; }
	L=$(sed -n 's|^LUN 0: /dev/\(sd[a-z]\); \(sd[a-z]\)15 userdata .*|\1 \2|p' "$rb")
	if [[ "$L" =~ ^(sd[a-z])\ (sd[a-z])$ ]] && [ "${BASH_REMATCH[1]}" = "${BASH_REMATCH[2]}" ]; then
		L=${BASH_REMATCH[1]}
		grep -qx "writable sd devices: $L() ${L}16(fedora) " "$rb" && echo "writable: $L + ${L}16 only (${L}15 userdata ro=1; LUN 0 is $L)" || {
			echo "writable devices are not $L + ${L}16 only: $(grep '^writable' "$rb")"; bad=1; }
	else
		echo "the record's LUN 0 line does not name one sdX disk and its sdX15 userdata: $(grep '^LUN 0' "$rb")"; bad=1
	fi
	return $bad
}
pc_check || { echo "PC CHECK FAILED: nothing done"; exit 7; }
[ "$MODE" = --pc-check ] && exit 0
LOG=$I/s4/s4-slot-$(date +%Y%m%d-%H%M%S)-i791back718.log
exec > >(tee -a $LOG) 2>&1
echo "== S4 slot (the rollback to install-7.18-sipoff: macos-boot $IMG_SHA256; line 585d06fb) $(date '+%F %T')"
[ -e ${ICELAND_ROOT}/build/runs/auto/TABLET-FIRST ] && pgrep -f 'auto-next|run-one' >/dev/null && { echo "the automated tablet queue runs: not now"; exit 8; }
touch $I/qemu/PAUSE
pgrep -f qemu-system-aarch64 >/dev/null && { echo "a QEMU guest runs: not now"; exit 8; }
bash $S/lead7/q7-s2.sh lock s4 < /dev/null || { echo "no tablet lock"; exit 6; }
stop_unlock() { echo "STOP before the write: $*"; bash $S/lead7/q7-s2.sh unlock s4 < /dev/null; exit 1; }
bash $S/s8p_outside_v2.sh before-install-s4-i791back718 < /dev/null | grep -E '^(outside|exit)'
grep -q "^outside: $OUTW" $O/outside-before-install-s4-i791back718.txt || stop_unlock "outside v2 before is not $OUTW"
echo "== the tablet copy $RIMG (7.18 804f397d, from the inst18 kit c718-sipoff-copy.sh)"
RGOT=$(timeout 300 ssh -n -o BatchMode=yes -o ConnectTimeout=8 tablet "sha256sum $RIMG" < /dev/null | cut -d' ' -f1)
[ "$RGOT" = "$IMG_SHA256" ] || stop_unlock "the tablet copy $RIMG is '$RGOT', not $IMG_SHA256: copy it again first"
echo "tablet copy: $RIMG = $IMG_SHA256"
echo "== dry run"
DRYLOG=$(mktemp /tmp/s4-i791back718-dry.XXXXXX)
bash $STEP1 --dry-run < /dev/null 2>&1 | tee $DRYLOG; rc=${PIPESTATUS[0]}
[ $rc = 0 ] || { rm -f $DRYLOG; stop_unlock "dry run exit $rc"; }
grep -q "^pre-write sha256 $PREV_SHA " $DRYLOG || { rm -f $DRYLOG; stop_unlock "the range does not hold install-7.20-sipoff's $PREV_SHA: tell the owner"; }
rm -f $DRYLOG
echo "pre-write: install-7.20-sipoff $PREV_SHA (what the range held)"
echo "== THE WRITE"
bash $STEP1 --i-have-the-owners-yes < /dev/null; rc=$?
echo "== write exit $rc"
[ $rc = 0 ] || { echo "STOP AFTER/AT THE WRITE (exit $rc): the lock stays; tell the orchestrator"; exit 2; }
bash $S/s8p_outside_v2.sh after-install-s4-i791back718 < /dev/null | grep -E '^(outside|exit)'
grep -q "^outside: $OUTW" $O/outside-after-install-s4-i791back718.txt || { echo "STOP: outside v2 changed by the write: the lock stays"; exit 3; }
echo "== ro-baseline (read only), compared with 7.9's record $BASE"
RB=$I/s4/ro-baseline-after-s4-i791back718.txt
timeout 1500 ssh -o BatchMode=yes -o ConnectTimeout=8 tablet 'bash -s' < $S/install-fable/ro-baseline.sh > $RB 2>&1
grep -E '^(LUN 0|sha256 A|outside|boot_b|writable|STOP)' $RB | cut -c1-160
rb_compare $RB || { echo "STOP: the read-only baseline differs from 7.9's record beyond macos-boot: the lock stays; tell the owner"; exit 4; }
bash $S/lead7/q7-s2.sh unlock s4 < /dev/null
rm -f $I/qemu/PAUSE
echo "== S4 done (the rollback to install-7.18-sipoff: macos-boot $IMG_SHA256; line 585d06fb) $(date '+%F %T')"
echo "BACK ON 7.18 (804f397d). To return to 7.19 (a new owner yes): OUTSIDE_WANT=1de00653 bash ${ICELAND_ROOT}/build/runs/surv10g/inst19/kit/scripts/s4-slot-i790-local.sh --owner-yes-install-7.19-sipoff (expects 804f397d, writes 80da43d8); from 7.19 to 7.20 (another new owner yes): OUTSIDE_WANT=1de00653 bash ${ICELAND_ROOT}/build/runs/surv10g/inst20/kit/scripts/s4-slot-i791-local.sh --owner-yes-install-7.20-sipoff"
