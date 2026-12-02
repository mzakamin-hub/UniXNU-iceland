#!/bin/bash
# nxb3a / nxb3b's extra pull (NXB item 3, 30 Nov; STAGED: the orchestrator copies it to runs/auto/pulls/<case>.sh only when the
# case is queued). The Wi-Fi upload A/B: READ ONLY on the tablet, nothing written or installed there, no download onto it.
# Three uploads tablet -> this PC over the existing ssh (the tablet's /bin/dd from /dev/zero to its stdout, 64 MiB, counted
# here with wc -c into nothing), at +2, +5.5 and +11 min after the collector starts (between FINAL1 pull bursts at 0, 9 and 15 min), each with a 20-ping burst from this PC
# beside it (ping under load). Same pull for both sides, so the A/B differs only by the line's icewifi_txerr word.
# results/<case>/upload.txt: "upload N: bytes B of 67108864 in S s (R KiB/s), exit E; ping loss L rtt ..."
C=${1:?case}
A=${ICELAND_ROOT}/build/runs/auto
D=${ICELAND_ROOT}/build/runs/macos-live-diag
O=$A/results/$C
OPTS="-i ${TABLET_SSH_KEY:?set TABLET_SSH_KEY} -o BatchMode=yes -o ConnectTimeout=8 -o UserKnownHostsFile=$D/known_hosts"
IP=$(cat $D/last-ip 2>/dev/null)
mkdir -p $O
[ -n "$IP" ] || { echo "no last-ip" > $O/upload.txt; exit 0; }
t0=$(date +%s)
up() {
	local n=$1 at=$2 now s e b rc
	now=$(( $(date +%s) - t0 )); [ $now -lt $at ] && sleep $(( at - now ))
	[ -e $A/STOP ] && return
	ping -n -c 20 -i 0.5 -W 2 $IP > $O/upload-ping-$n.txt 2>&1 &
	s=$(date +%s.%N)
	timeout 180 ssh $OPTS iceland@$IP "/bin/dd if=/dev/zero bs=1048576 count=64 2>/dev/null" | wc -c > $O/upload-bytes-$n.txt
	rc=${PIPESTATUS[0]}
	b=$(tr -dc 0-9 < $O/upload-bytes-$n.txt)
	e=$(date +%s.%N)
	wait
	echo "upload $n: bytes $b of 67108864 in $(awk -v s=$s -v e=$e 'BEGIN{printf "%.1f", e-s}') s ($(awk -v s=$s -v e=$e -v b=$b 'BEGIN{printf "%d", b/1024/(e-s)}') KiB/s), exit $rc; ping $(grep -o '[0-9.]*% packet loss' $O/upload-ping-$n.txt | sed 's/ packet loss//; s/^/loss /') $(grep -o 'rtt .*' $O/upload-ping-$n.txt)" >> $O/upload.txt
}
: > $O/upload.txt
up 1 120
up 2 330
up 3 660
echo "done $(date +%T)" >> $O/upload.txt
