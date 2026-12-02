#!/bin/bash
# dp4c's extra pull (DP4, 30 Nov; the orchestrator copies this to runs/auto/pulls/dp4c.sh): READ ONLY = final1's pulls
# (runs/final1/lines/pulls/final1.sh: PWR's ping bursts, CH2's watchdog look) + one copy of the census lines from the kmsg
# mirror's boot.txt at +4 min (the census runs 60 s after the kernel's start; boot.txt holds the run's first 1 MiB).
C=${1:-dp4c}
A=${ICELAND_ROOT}/build/runs/auto
D=${ICELAND_ROOT}/build/runs/macos-live-diag
O=$A/results/$C
OPTS="-i ${TABLET_SSH_KEY:?set TABLET_SSH_KEY} -o BatchMode=yes -o ConnectTimeout=8 -o UserKnownHostsFile=$D/known_hosts"
IP=$(cat $D/last-ip 2>/dev/null)
mkdir -p $O
bash ${ICELAND_ROOT}/build/runs/pwr/scripts/pwr-pull.sh "$C" &
bash ${ICELAND_ROOT}/build/runs/ch2/scripts/ch2-pull.sh "$C" 20 &
sleep 240
[ -n "$IP" ] && timeout 90 ssh $OPTS iceland@$IP "cat /private/var/tmp/iceland-kmsg/boot.txt /private/var/tmp/iceland-kmsg/last.txt 2>/dev/null" 2>/dev/null \
	| grep -a -e 'icedp' | awk '!s[$0]++' > $O/census.txt
wait
