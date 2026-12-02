#!/bin/bash
# AUTO2 nxaboostb (30 Nov): the boost A/B pull, READ ONLY on the tablet (iceland user over key-login SSH; nothing written or
# left running there). Same as nxaboost.sh but for the case name.
#   nxa-load-guard.sh  the six timed load loops (+75 s, then every 52 s) + the live abort guard (load.txt, guard.txt)
#   lit ping burst     PWR's first burst only, in pwr-pull.sh's form (ping.txt "lit T: loss N% rtt ..."), ICMP from this PC;
#                      its dark bursts (+9 / +15 min) are left out: the second would hold the collector past the 900 s run
#   ch2-pull.sh 14     CH2's watchdog looks at +1 and +8 min (wdt-1 / wdt-2), inside reset-after=900 (final1's 20 = +14 min)
C=${1:-nxaboostb}
O=${ICELAND_ROOT}/build/runs/auto/results/$C
bash ${ICELAND_ROOT}/build/runs/auto2/stage/bin/nxa-load-guard.sh "$C" &
(
	IP=$(cat ${ICELAND_ROOT}/build/runs/macos-live-diag/last-ip 2>/dev/null); mkdir -p $O
	[ -n "$IP" ] || { echo "no last-ip" > $O/ping.txt; exit 0; }
	ping -n -c 30 -i 1 -W 2 $IP > $O/ping-lit.txt 2>&1
	echo "lit $(date +%T): $(grep -o '[0-9.]*% packet loss' $O/ping-lit.txt | sed 's/ packet loss//; s/^/loss /') $(grep -o 'rtt .*' $O/ping-lit.txt)" > $O/ping.txt
) &
bash ${ICELAND_ROOT}/build/runs/ch2/scripts/ch2-pull.sh "$C" 14
wait
