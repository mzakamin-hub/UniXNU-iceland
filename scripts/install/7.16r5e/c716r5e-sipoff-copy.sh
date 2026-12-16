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
# install-7.16 c716r5e-sipoff-copy (INTEGRATE4 lane, 12 Dec 2026, from integrate3/scripts/c713-copy.sh b5467631). The 7.16 image to the tablet (Linux side)
# as the slot script's verified copy: macos-boot.img.zst -> ~/iceland-install/i784/, unpacked there, sha256 there = the PC image's.
# A plain file copy into the Linux home: NO partition write, no sudo. NOT RUN by this lane: the orchestrator runs it.
# ssh eats stdin: run it directly (bash c716r5e-sipoff-copy.sh), never piped into bash; every ssh here is ssh -n, scp has < /dev/null.
#   bash c716r5e-sipoff-copy.sh --dry              the PC-side checks only (no ssh, nothing reaches the tablet)
#   bash c716r5e-sipoff-copy.sh [record file]      the copy (default record: runs/surv10g/inst17r5e/kit/logs/p716r5e-sipoff-copy.txt)
set -euo pipefail
B=${ICELAND_ROOT}/build
OUT=$B/private/install-s0/install-7.16r5e-sipoff
DRY=0; [ "${1:-}" = --dry ] && { DRY=1; shift; }
REC=${1:-$B/runs/surv10g/inst17r5e/kit/logs/p716r5e-sipoff-copy.txt}
RD='iceland-install/i784'                      # under the tablet user's home; the slot script's RIMG is ~/$RD/macos-boot.img
SSH=(ssh -n -o BatchMode=yes -o ConnectTimeout=8 tablet)
N=$(cut -d' ' -f1 $OUT/macos-boot.img.sha256)
[[ "$N" =~ ^[0-9a-f]{64}$ ]] || { echo "no image pin in $OUT"; exit 1; }
grep -q "^export IMG_SHA256=$N\$" $B/runs/surv10g/inst17r5e/kit/scripts/s4-slot-i784-local.sh || { echo "the slot script does not write $N"; exit 1; }
[ "$(sha256sum $OUT/macos-boot.img | cut -d' ' -f1)" = $N ] || { echo "the PC image is not $N"; exit 1; }
Z=$OUT/macos-boot.img.zst
[ "$(sha256sum $Z | cut -d' ' -f1)" = "$(cut -d' ' -f1 $Z.sha256)" ] || { echo "the zst is not its recorded sha256"; exit 1; }
[ "$(zstd -dc $Z | sha256sum | cut -d' ' -f1)" = $N ] || { echo "the zst does not unpack to $N"; exit 1; }
if [ $DRY = 1 ]; then
	echo "COPY DRY PASS: $Z ($(stat -c %s $Z) B, sha256 $(cut -c1-16 $Z.sha256)) unpacks to $N = the slot script's IMG_SHA256; would go to tablet:~/$RD (record $REC); nothing sent"
	exit 0
fi
echo "== c716r5e-sipoff-copy $(date '+%F %T'): $Z ($(stat -c %s $Z) B) -> tablet:~/$RD (image $N)"
"${SSH[@]}" "command -v zstd >/dev/null && mkdir -p ~/$RD && df -BM --output=avail ~/$RD | tail -1" < /dev/null | tee /dev/stderr | grep -q '[0-9]M' || { echo "no zstd on the tablet, or no folder"; exit 1; }
scp -o BatchMode=yes -o ConnectTimeout=8 $Z tablet:$RD/macos-boot.img.zst < /dev/null
GOT=$("${SSH[@]}" "cd ~/$RD && zstd -d -f -q macos-boot.img.zst -o macos-boot.img && stat -c %s macos-boot.img && sha256sum macos-boot.img" < /dev/null)
echo "$GOT"
echo "$GOT" | sed -n 1p | grep -qx 536870912 || { echo "the tablet copy is not 536870912 B"; exit 1; }
echo "$GOT" | sed -n 2p | grep -q "^$N  macos-boot.img\$" || { echo "the tablet copy is NOT $N: do not write"; exit 1; }
mkdir -p "$(dirname "$REC")"; echo "$GOT" | sed -n 2p > "$REC"
echo "COPY PASS: tablet ~/$RD/macos-boot.img = $N (record $REC)"
