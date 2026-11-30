#!/bin/bash
# SPDX-License-Identifier: MIT
# W1 from the PC (plan S8, MACOS-REPLACES-BLISSROM.md section 5): mk-userdata.py's image streamed over SSH into the
# tablet's userdata partition by w1-write.py on Fedora. Nothing of the image is copied to Fedora's disk.
#
#   w1-run.sh --dry-run                  --manifest-sha256 HEX [--image DIR] [--host tablet] [--out DIR]
#   w1-run.sh --i-have-the-owners-yes    --manifest-sha256 HEX [--image DIR] [--host tablet] [--out DIR]
#
# --i-have-the-owners-yes is the ONLY way to write: pass it only after the owner said yes in chat to the numbers on
# W1-SHEET.md (the manifest SHA-256 among them). Without one of the two flags nothing runs.
# Steps: the image is re-checked here (mk-userdata.py check: every range re-hashed from its source); its
# userdata.json must hash to --manifest-sha256; w1-write.py goes to the tablet (~/iceland-w1/, checked by SHA-256);
# then `w1-write.py emit DIR | ssh HOST sudo -n python3 -I ~/iceland-w1/w1-write.py write --manifest-sha256 HEX
# [--dry-run]`, whose report is kept in the run folder (build/runs/s8/<stamp>-w1-<mode>/). After a write, read-only
# post-checks: lsblk (no new mapping) and the writer's own LUN 0 GPT line.
# W1_TEST_ROOT=DIR (w1-test.sh, the PC proof): no ssh at all; the writer runs here with --test-root DIR.
set -u
set -o pipefail
HERE=$(cd "$(dirname "$0")" && pwd)
MODE= SHA= IMAGE= HOST=tablet OUT=
while [ $# -gt 0 ]; do
	case "$1" in
	--dry-run) [ -z "$MODE" ] || { echo "one mode only"; exit 3; }; MODE=dryrun ;;
	--i-have-the-owners-yes) [ -z "$MODE" ] || { echo "one mode only"; exit 3; }; MODE=write ;;
	--manifest-sha256) SHA=${2:-}; shift ;;
	--image) IMAGE=${2:-}; shift ;;
	--host) HOST=${2:-}; shift ;;
	--out) OUT=${2:-}; shift ;;
	*) echo "unknown argument $1"; exit 3 ;;
	esac
	shift
done
[ -n "$MODE" ] || { echo "w1-run.sh: --dry-run or --i-have-the-owners-yes (only after the owner's yes in chat): nothing done"; exit 3; }
[[ "$SHA" =~ ^[0-9a-f]{64}$ ]] || { echo "w1-run.sh: --manifest-sha256 HEX (64 lower-case hex digits, from W1-SHEET.md)"; exit 3; }
S8=${ICELAND_ROOT}/build/runs/s8
[ -n "$IMAGE" ] || IMAGE=$(ls -d $S8/2026*-s8-3-userdata 2>/dev/null | tail -1)
[ -f "$IMAGE/userdata.json" ] && [ -f "$IMAGE/userdata.img" ] || { echo "w1-run.sh: no image in '$IMAGE'"; exit 3; }
[ -n "$OUT" ] || OUT=$S8/$(date +%Y%m%d-%H%M%S)-w1-$MODE
mkdir -p "$OUT"
exec > >(tee -a "$OUT/w1-run.log") 2>&1
echo "== w1-run.sh $MODE $(date '+%F %T %Z'); image $IMAGE; host ${W1_TEST_ROOT:+(test root $W1_TEST_ROOT, no ssh)}${W1_TEST_ROOT:-$HOST}"
got=$(sha256sum "$IMAGE/userdata.json" | cut -d' ' -f1)
[ "$got" = "$SHA" ] || { echo "STOP: userdata.json is $got, not the confirmed $SHA: nothing done"; exit 2; }
echo "manifest: $got (= the confirmed number)"
W=$(sha256sum "$HERE/w1-write.py" | cut -d' ' -f1)
echo "writer: $HERE/w1-write.py $W"
echo "== mk-userdata.py check (every range re-hashed from its source)"
python3 -I "$HERE/mk-userdata.py" check "$IMAGE" > "$OUT/check.txt" 2>&1
st=$?
tail -1 "$OUT/check.txt"
[ $st = 0 ] || { echo "STOP: the image does not pass its check: nothing done"; exit 2; }
WARGS=(write --manifest-sha256 "$SHA")
[ "$MODE" = dryrun ] && WARGS+=(--dry-run)
if [ -n "${W1_TEST_ROOT:-}" ]; then
	echo "== the writer, locally on the test root (no ssh)"
	python3 -I "$HERE/w1-write.py" emit "$IMAGE" | python3 -I "$HERE/w1-write.py" "${WARGS[@]}" --test-root "$W1_TEST_ROOT" \
		> "$OUT/report.txt"
	rc=("${PIPESTATUS[@]}")
else
	SSH=(ssh -o BatchMode=yes -o ConnectTimeout=8 -o ServerAliveInterval=15 -o ServerAliveCountMax=8 "$HOST")
	echo "== the tablet: sudo -n, python3, the writer (~/iceland-w1/w1-write.py)"
	"${SSH[@]}" 'sudo -n true && python3 --version && uname -r && cat /proc/sys/kernel/random/boot_id' > "$OUT/remote-pre.txt" 2>&1 ||
		{ cat "$OUT/remote-pre.txt"; echo "STOP: no ssh / sudo -n on $HOST: nothing done"; exit 2; }
	cat "$OUT/remote-pre.txt"
	"${SSH[@]}" 'mkdir -p ~/iceland-w1 && cat > ~/iceland-w1/w1-write.py && sha256sum ~/iceland-w1/w1-write.py' \
		< "$HERE/w1-write.py" > "$OUT/remote-writer.txt" 2>&1
	grep -q "^$W " "$OUT/remote-writer.txt" || { cat "$OUT/remote-writer.txt"; echo "STOP: the writer on $HOST is not $W"; exit 2; }
	echo "== emit | ssh $HOST sudo -n python3 -I ~/iceland-w1/w1-write.py ${WARGS[*]}"
	python3 -I "$HERE/w1-write.py" emit "$IMAGE" |
		"${SSH[@]}" "sudo -n python3 -I \$HOME/iceland-w1/w1-write.py ${WARGS[*]}" > "$OUT/report.txt"
	rc=("${PIPESTATUS[@]}")
fi
cat "$OUT/report.txt"
echo "exit codes: emit ${rc[0]}, writer ${rc[1]}"
if [ "$MODE" = write ] && [ -z "${W1_TEST_ROOT:-}" ]; then
	echo "== after the write, read only: lsblk (no new mapping expected)"
	"${SSH[@]}" 'lsblk -o NAME,MAJ:MIN,SIZE,TYPE,PARTLABEL,MOUNTPOINTS' > "$OUT/lsblk-after.txt" 2>&1
	cat "$OUT/lsblk-after.txt"
fi
if [ "$MODE" = write ]; then
	grep -q '^W1 VERDICT: PASS' "$OUT/report.txt" && [ "${rc[1]}" = 0 ] && v=PASS || v=FAIL
	echo "W1 RUN: $v ($OUT)"
	[ $v = PASS ] && echo "next (read only): Fedora reboots normally; U-Boot's next start shows gate 0013 closed (no BlissROM entry)"
else
	grep -q '^W1 DRY RUN: PASS' "$OUT/report.txt" && [ "${rc[1]}" = 0 ] && v=PASS || v=FAIL
	echo "W1 DRY RUN (PC side): $v ($OUT)"
fi
[ $v = PASS ]
