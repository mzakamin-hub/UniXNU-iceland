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
