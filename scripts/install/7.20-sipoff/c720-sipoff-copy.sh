# INST20 (23 Dec 2026): copy of runs/surv10g/inst19/kit/scripts/c719-sipoff-copy.sh for install-7.20-sipoff (tablet ~/iceland-install/i791, slot script s4-slot-i791-local.sh); names/paths by exact replacement (runs/surv10g/inst20/tools/mk720.py). Logic: the copy wants the word --owner-yes-copy-7.20, every other word with a - except --dry is refused (7.19 took it as the name of the record file and copied); at least 2000 MB free on the tablet (7.19 took any number), read before the folder is made; refuses while a placeholder is in the slot script.
# INST19 (22 Dec 2026): copy of runs/surv10g/inst18/kit/scripts/c718-sipoff-copy.sh for install-7.19-sipoff (image 80da43d8 -> tablet ~/iceland-install/i790, slot script s4-slot-i790-local.sh); retargeted names/paths only, checks unchanged.
# INST18 (18 Dec 2026): copy of runs/surv10g/inst17r8/kit/scripts/c717r8-sipoff-copy.sh for install-7.18-sipoff (kernel inst18w12b 2972d71e, W a59591f1, add-on allk-27w12 73cfdc0d / trustcache 437f9d97, line 585d06fb unchanged; tablet dir i789); retargeted names/paths/pins only, checks unchanged. One fix besides names: the tablet free-space line went through `tee /dev/stderr`, which failed once on 17 Dec ("Permission denied" over ssh); it now goes to the log file $CLOG (kit logs/c718-sipoff-copy-HHMMSS.log) with tee -a. The check after it (grep for a number of MiB) is unchanged.
# INST17R8 (17 Dec 2026): copy of runs/surv10g/inst17r7/kit/scripts for install-7.17r8-sipoff (kernel inst17r8f fc71c99b, W 6685c6e8, add-on allk-26f 34e63d21 / trustcache 69d1b430, line 585d06fb unchanged; tablet dir i788); retargeted names/paths/pins only, checks unchanged.
# INST17R7 (17 Dec 2026): copy of runs/surv10g/inst17r6/kit/scripts for install-7.17r8-sipoff (kernel inst17r7d 65616575, W ad53a7e1, add-on allk-26c 286b418c / trustcache 69d1b430, line 585d06fb unchanged); retargeted names/paths/pins only, checks unchanged.
# INST17R6 (17 Dec 2026): c717r8-sipoff-copy.sh: image 0f00a260 -> tablet ~/iceland-install/i788 (slot script s4-slot-i788-local.sh).
# INST17R5E (16 Dec 2026): copy of runs/surv10g/inst17r5d/kit/scripts for install-7.16r5e-sipoff (kernel inst17r5e 0bb87668, W c6d1d7d7, add-on allk-25r5, line 585d06fb unchanged, icewifi_rxbatch default 64); retargeted names/paths/pins only, checks unchanged; slot PREV_SHA install-7.16r3c-sipoff 87f48046; rollback target install-7.15 f9a73a60.
# INST17R5D (16 Dec 2026): copy of runs/surv10g/inst17r4/kit/scripts (the r4 kit) for install-7.16r5e-sipoff (kernel inst17r5e 0bb87668, W c6d1d7d7, driver object ath12k-r5 fe26fd51, add-on allk-25r5, line 585d06fb unchanged); retargeted names/paths/pins only, checks unchanged; the slot script expects the range to hold install-7.16r3c-sipoff 87f48046 (PREV_SHA); rollback target still install-7.15 f9a73a60.
# INST17R4 (16 Dec 2026): copy of runs/surv10g/inst17r3c/kit/scripts/c716r3c-sipoff-copy.sh for install-7.16r5e-sipoff (variant B line 585d06fb unchanged: A + icecsr_fs=1; kernel inst17r5e 0bb87668, W c6d1d7d7, driver object ath12k-r5 fe26fd51, add-on allk-25r5); retargeted names/paths/pins only, checks unchanged; rollback target still install-7.15 f9a73a60.
# INST17R3C (16 Dec 2026): variant B (install-7.16r5e-sipoff: line 585d06fb = A + icecsr_fs=1, image 7b4110b4, tablet dir i784), generated from c716r5e-copy.sh (variant A) by renaming and re-pinning only; checks unchanged.
# INST17R3C (16 Dec 2026): copy of runs/surv10g/inst17r3b/kit/scripts/c716r3b-copy.sh for install-7.16r5e-sipoff (variant A, line 537a4d06 = SIP fs on; kernel inst17r5e 0bb87668, W c6d1d7d7, image beb28115, add-on allk-25r5); retargeted names/paths/pins only, checks unchanged; rollback target still install-7.15 f9a73a60.
# INST17R3B (16 Dec 2026): copy of runs/surv10g/inst17r3/kit/scripts/c716r3-copy.sh for install-7.16r5e-sipoff (kernel inst17r5e 0bb87668, W c6d1d7d7, add-on allk-25r5); retargeted names/paths/pins only, checks unchanged; rollback target still install-7.15 f9a73a60.
# INST17R3 (16 Dec 2026): copy of runs/surv10g/inst17r2/kit/scripts/c716r2-copy.sh for install-7.16r5e-sipoff (kernel inst17r5e 0bb87668, W c6d1d7d7, add-on allk-25r5); retargeted names/paths/pins only, checks unchanged; rollback target still install-7.15 f9a73a60.
# INST17R2 (16 Dec 2026): copy of runs/surv10g/inst17r1/kit/scripts/c716r1-copy.sh for install-7.16r5e-sipoff: image beb28115, tablet dir ~/iceland-install/i784, slot script s4-slot-i784-local.sh.
# INST17R1 (16 Dec 2026): copy of runs/surv10g/inst17/kit/scripts/c716-copy.sh for install-7.16r1: image 68bfcdb6, tablet dir ~/iceland-install/i776, slot script s4-slot-i776-local.sh.
# INST17 (15 Dec 2026): retarget of inst16 c715-copy.sh to install-7.16: tablet ~/iceland-install/i776, image N below; 01-retarget716.py.
# INST16 (15 Dec 2026): retarget of integrates4/scripts/c715-copy.sh (install-7.15) to install-7.16: 7.15 -> 7.16, 7.13 -> 7.15 (the PREV the range must hold now), i774 -> i776, lane paths surv10g/inst16/kit.
#!/bin/bash
# install-7.16 c720-sipoff-copy (INTEGRATE4 lane, 12 Dec 2026, from integrate3/scripts/c713-copy.sh b5467631). The 7.16 image to the tablet (Linux side)
# as the slot script's verified copy: macos-boot.img.zst -> ~/iceland-install/i791/, unpacked there, sha256 there = the PC image's.
# A plain file copy into the Linux home: NO partition write, no sudo. NOT RUN by this lane: the orchestrator runs it.
# ssh eats stdin: run it directly (bash c720-sipoff-copy.sh), never piped into bash; every ssh here is ssh -n, scp has < /dev/null.
#   bash c720-sipoff-copy.sh --dry              the PC-side checks only (no ssh, nothing reaches the tablet)
#   bash c720-sipoff-copy.sh --owner-yes-copy-7.20 [record file]      the copy: ONLY after the owner's own yes to the 7.20 write (default record: runs/surv10g/inst20/kit/logs/p720-sipoff-copy.txt)
set -euo pipefail
B=${ICELAND_ROOT}/build
OUT=$B/private/install-s0/install-7.20-sipoff
case "${1:-}" in
--dry) DRY=1; shift;;
--owner-yes-copy-7.20) DRY=0; shift;;
*) echo "REFUSED: the first word is '${1:-}'. --owner-yes-copy-7.20 starts the copy to the tablet (only after the owner's yes to the 7.20 write); --dry runs the PC-side checks only. Nothing copied."; exit 9;;
esac
[ $# -le 1 ] || { echo "REFUSED: after the first word at most one record file. Nothing copied."; exit 9; }
case "${1:-}" in -*) echo "REFUSED: '$1' is not a record file. Nothing copied."; exit 9;; esac
REC=${1:-$B/runs/surv10g/inst20/kit/logs/p720-sipoff-copy.txt}
CLOG=$B/runs/surv10g/inst20/kit/logs/c720-sipoff-copy-$(date +%H%M%S).log   # INST18: was tee /dev/stderr (Permission denied over ssh on 17 Dec)
RD='iceland-install/i791'                      # under the tablet user's home; the slot script's RIMG is ~/$RD/macos-boot.img
SSH=(ssh -n -o BatchMode=yes -o ConnectTimeout=8 tablet)
SLOT=$B/runs/surv10g/inst20/kit/scripts/s4-slot-i791-local.sh
ph=0; grep -qE '@[A-Z0-9]+_SHA256@' "$SLOT" "$0" || ph=$?; [ "$ph" = 1 ] || { echo "REFUSED: $SLOT still has an unfilled sha256 placeholder, or cannot be read (runs/surv10g/inst20/tools/fill720.sh fills them)"; exit 9; }
N=$(cut -d' ' -f1 $OUT/macos-boot.img.sha256)
[[ "$N" =~ ^[0-9a-f]{64}$ ]] || { echo "no image pin in $OUT"; exit 1; }
grep -q "^export IMG_SHA256=$N\$" $B/runs/surv10g/inst20/kit/scripts/s4-slot-i791-local.sh || { echo "the slot script does not write $N"; exit 1; }
[ "$(sha256sum $OUT/macos-boot.img | cut -d' ' -f1)" = $N ] || { echo "the PC image is not $N"; exit 1; }
Z=$OUT/macos-boot.img.zst
[ "$(sha256sum $Z | cut -d' ' -f1)" = "$(cut -d' ' -f1 $Z.sha256)" ] || { echo "the zst is not its recorded sha256"; exit 1; }
[ "$(zstd -dc $Z | sha256sum | cut -d' ' -f1)" = $N ] || { echo "the zst does not unpack to $N"; exit 1; }
if [ $DRY = 1 ]; then
	echo "COPY DRY PASS: $Z ($(stat -c %s $Z) B, sha256 $(cut -c1-16 $Z.sha256)) unpacks to $N = the slot script's IMG_SHA256; would go to tablet:~/$RD (record $REC); nothing sent"
	exit 0
fi
echo "== c720-sipoff-copy $(date '+%F %T'): $Z ($(stat -c %s $Z) B) -> tablet:~/$RD (image $N)"
FREE=$("${SSH[@]}" "command -v zstd >/dev/null && df -BM --output=avail ~/${RD%/*} | tail -1" < /dev/null | tee -a "$CLOG" | tr -dc '0-9') || { echo "no zstd on the tablet, or no folder ~/${RD%/*}: nothing copied"; exit 1; }
[[ "$FREE" =~ ^[0-9]+$ ]] || { echo "the free space on the tablet could not be read: nothing copied"; exit 1; }
[ "$FREE" -ge 2000 ] || { echo "only $FREE MB free on the tablet, 2000 MB needed: nothing copied"; exit 1; }
echo "free on the tablet: $FREE MB (at least 2000 MB needed)"
"${SSH[@]}" "mkdir -p ~/$RD" < /dev/null || { echo "the folder ~/$RD could not be made: nothing copied"; exit 1; }
scp -o BatchMode=yes -o ConnectTimeout=8 $Z tablet:$RD/macos-boot.img.zst < /dev/null
GOT=$("${SSH[@]}" "cd ~/$RD && zstd -d -f -q macos-boot.img.zst -o macos-boot.img && stat -c %s macos-boot.img && sha256sum macos-boot.img" < /dev/null)
echo "$GOT"
echo "$GOT" | sed -n 1p | grep -qx 536870912 || { echo "the tablet copy is not 536870912 B"; exit 1; }
echo "$GOT" | sed -n 2p | grep -q "^$N  macos-boot.img\$" || { echo "the tablet copy is NOT $N: do not write"; exit 1; }
mkdir -p "$(dirname "$REC")"; echo "$GOT" | sed -n 2p > "$REC"
echo "COPY PASS: tablet ~/$RD/macos-boot.img = $N (record $REC)"
