#!/bin/bash
# dp6t's extra pull (DP6, 1 Dec; the orchestrator copies this to runs/auto/pulls/dp6t.sh): READ ONLY = runs/dp4/lines/pulls/dp4c.sh
# (final1's pulls: PWR's ping bursts, CH2's watchdog look) + the icedp lines (census at 60 s, the I2C3 read test at 90 s) from the
# kmsg mirror's boot.txt / last.txt at +4 min and again at +8 min (new lines appended) into dp6t-icedp.txt. Short standard
# (reset-after 780 s, watch 17 min): CH2's pull told 17 min.
C=${1:-dp6t}
A=${ICELAND_ROOT}/build/runs/auto
D=${ICELAND_ROOT}/build/runs/macos-live-diag
O=$A/results/$C
OPTS="-i ${TABLET_SSH_KEY:?set TABLET_SSH_KEY} -o BatchMode=yes -o ConnectTimeout=8 -o UserKnownHostsFile=$D/known_hosts"
IP=$(cat $D/last-ip 2>/dev/null)
mkdir -p $O
bash ${ICELAND_ROOT}/build/runs/pwr/scripts/pwr-pull.sh "$C" &
bash ${ICELAND_ROOT}/build/runs/ch2/scripts/ch2-pull.sh "$C" 17 &
for at in 240 240; do
	sleep $at
	[ -e $A/STOP ] && break
	[ -n "$IP" ] && timeout 90 ssh $OPTS iceland@$IP "cat /private/var/tmp/iceland-kmsg/boot.txt /private/var/tmp/iceland-kmsg/last.txt 2>/dev/null" 2>/dev/null \
		| grep -a -e 'icedp' | cut -c1-700 >> $O/dp6t-icedp.txt
	awk '!s[$0]++' $O/dp6t-icedp.txt > $O/.dp6t && mv $O/.dp6t $O/dp6t-icedp.txt
done
wait
